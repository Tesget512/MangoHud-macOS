#include "macos_gpu_telemetry.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

#define CHECK_NEAR(actual, expected, eps)                                                \
    do {                                                                                 \
        const double a_ = static_cast<double>(actual);                                   \
        const double e_ = static_cast<double>(expected);                                 \
        if (!(std::fabs(a_ - e_) <= (eps))) {                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.6f, expected %.6f (eps %.6f)\n",    \
                         __FILE__, __LINE__, #actual, a_, e_, static_cast<double>(eps)); \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;

void test_pci_id_decoding()
{
    uint32_t value = 0;
    const uint8_t nv_vendor_4[4] = { 0xde, 0x10, 0x00, 0x00 };
    CHECK(decode_macos_pci_id_bytes(nv_vendor_4, sizeof(nv_vendor_4), value));
    CHECK(value == kMacOSPciVendorNVIDIA);

    const uint8_t amd_vendor_4[4] = { 0x02, 0x10, 0x00, 0x00 };
    CHECK(decode_macos_pci_id_bytes(amd_vendor_4, sizeof(amd_vendor_4), value));
    CHECK(value == kMacOSPciVendorAMD);

    const uint8_t nv_device_2[2] = { 0x84, 0x26 };
    CHECK(decode_macos_pci_id_bytes(nv_device_2, sizeof(nv_device_2), value));
    CHECK(value == 0x2684u);

    const uint8_t too_short[1] = { 0xde };
    CHECK(!decode_macos_pci_id_bytes(too_short, sizeof(too_short), value));
    CHECK(!decode_macos_pci_id_bytes(nullptr, 4, value));
}

void test_nvidia_nvaccel_typical_turing_ampere_ada()
{
    MacOSPerfStatsMap stats = {
        { "Device Utilization %", 73.0 },
        { "GPU Core Utilization %", 73.0 },
        { "GPU Memory Utilization %", 42.0 },
        { "Temperature(C)", 64.0 },
        { "inUseVidMemoryBytes", 4.5 * kGiB },
        { "vramFreeBytes", 11.5 * kGiB },
    };

    gpu_metrics m;
    MacOSGpuTelemetryMeta meta;
    parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m, &meta);

    CHECK(m.load == 73);
    CHECK(m.temp == 64);
    CHECK(meta.gpu_memory_utilization_percent == 42);
    CHECK_NEAR(m.sys_vram_used, 4.5, 1e-4);
    CHECK_NEAR(m.memoryTotal, 16.0, 1e-4);

    // Unsupported NVAccel sensors must remain negative sentinels.
    CHECK(m.CoreClock == -1);
    CHECK(m.MemClock == -1);
    CHECK(m.powerUsage < 0.0f);
    CHECK(m.powerLimit < 0.0f);
    CHECK(m.fan_speed == -1);
    CHECK(m.voltage == -1);
    CHECK(m.junction_temp == -1);
    CHECK(m.memory_temp == -1);
    CHECK(m.proc_vram_used < 0.0f);

    const auto vis = macos_gpu_hud_visibility(m);
    CHECK(vis.show_gpu_row);
    CHECK(vis.show_load);
    CHECK(vis.show_temp);
    CHECK(!vis.show_core_clock);
    CHECK(!vis.show_power);
    CHECK(!vis.show_efficiency);
    CHECK(!vis.show_fan);
    CHECK(!vis.show_voltage);
    CHECK(vis.show_vram_row);
    CHECK(vis.show_vram);
    CHECK(!vis.show_mem_clock);
}

void test_nvidia_nvaccel_blackwell_and_invalid_temps()
{
    // Blackwell (RTX 50 series): Temperature(C) omitted completely.
    {
        MacOSPerfStatsMap stats = {
            { "GPU Core Utilization %", 88.4 },
            { "inUseVidMemoryBytes", 8.0 * kGiB },
            { "vramFreeBytes", 24.0 * kGiB },
        };
        gpu_metrics m;
        parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m);
        CHECK(m.load == 88);
        CHECK(m.temp == -1);
        CHECK_NEAR(m.sys_vram_used, 8.0, 1e-4);
        CHECK_NEAR(m.memoryTotal, 32.0, 1e-4);
        const auto vis = macos_gpu_hud_visibility(m);
        CHECK(vis.show_gpu_row);
        CHECK(vis.show_load);
        CHECK(!vis.show_temp);
        CHECK(vis.show_vram);
    }

    // Out-of-range temperature values (0 C, 126 C, 0xffffffff) must be rejected.
    const double invalid_temps[] = {
        0.0,
        -5.0,
        126.0,
        static_cast<double>(0xffffffffu),
        std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
    };
    for (double bad_temp : invalid_temps) {
        MacOSPerfStatsMap stats = {
            { "Device Utilization %", 25.0 },
            { "Temperature(C)", bad_temp },
        };
        gpu_metrics m;
        parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m);
        CHECK(m.load == 25);
        CHECK(m.temp == -1);
        CHECK(!macos_gpu_hud_visibility(m).show_temp);
    }

    // Boundary temperatures 1 C and 125 C are valid per NVAccel::sampleTemperature.
    for (int edge : { kMacOSNVAccelTempMinC, kMacOSNVAccelTempMaxC }) {
        MacOSPerfStatsMap stats = { { "Temperature(C)", static_cast<double>(edge) } };
        gpu_metrics m;
        parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m);
        CHECK(m.temp == edge);
        CHECK(macos_gpu_hud_visibility(m).show_temp);
    }
}

void test_nvidia_nvaccel_missing_and_stale_metrics_no_fake_zeros()
{
    // Stale utilization removed by NVAccel while temperature remains valid.
    {
        MacOSPerfStatsMap stats = {
            { "Temperature(C)", 58.0 },
        };
        gpu_metrics m;
        parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m);
        CHECK(m.load == -1);
        CHECK(m.temp == 58);
        const auto vis = macos_gpu_hud_visibility(m);
        CHECK(vis.show_gpu_row);
        CHECK(!vis.show_load);
        CHECK(vis.show_temp);
        CHECK(!vis.show_vram_row);
    }

    // Memory bus utilization % alone must NOT fabricate VRAM GiB usage.
    {
        MacOSPerfStatsMap stats = {
            { "GPU Memory Utilization %", 65.0 },
            { "vramFreeBytes", 10.0 * kGiB },
        };
        gpu_metrics m;
        MacOSGpuTelemetryMeta meta;
        parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m, &meta);
        CHECK(meta.gpu_memory_utilization_percent == 65);
        CHECK(m.sys_vram_used < 0.0f);
        CHECK(m.memoryTotal < 0.0f);
        const auto vis = macos_gpu_hud_visibility(m);
        CHECK(!vis.show_gpu_row);
        CHECK(!vis.show_vram_row);
        CHECK(!vis.show_vram);
    }

    // Non-positive optional clock/power placeholders must stay hidden.
    {
        MacOSPerfStatsMap stats = {
            { "Core Clock(MHz)", 0.0 },
            { "Memory Clock(MHz)", 0.0 },
            { "Total Power(W)", 0.0 },
            { "Fan Speed(%)", -1.0 },
        };
        gpu_metrics m;
        parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m);
        const auto vis = macos_gpu_hud_visibility(m);
        CHECK(!vis.show_gpu_row);
        CHECK(!vis.show_core_clock);
        CHECK(!vis.show_mem_clock);
        CHECK(!vis.show_power);
        CHECK(!vis.show_fan);
    }

    // Positive forward-compatible optional sensors are accepted when exposed.
    {
        MacOSPerfStatsMap stats = {
            { "Device Utilization %", 99.6 },
            { "Core Clock(MHz)", 2610.0 },
            { "Memory Clock(MHz)", 10501.0 },
            { "Total Power(W)", 245.5 },
            { "Fan Speed(%)", 52.0 },
        };
        gpu_metrics m;
        parse_macos_ioaccel_stats(kMacOSPciVendorNVIDIA, stats, m);
        CHECK(m.load == 100);
        CHECK(m.CoreClock == 2610);
        CHECK(m.MemClock == 10501);
        CHECK_NEAR(m.powerUsage, 245.5, 1e-3);
        CHECK(m.fan_speed == 52);
        CHECK(!m.fan_rpm);
        const auto vis = macos_gpu_hud_visibility(m);
        CHECK(vis.show_core_clock);
        CHECK(vis.show_mem_clock);
        CHECK(vis.show_power);
        CHECK(vis.show_efficiency);
        CHECK(vis.show_fan);
    }
}

void test_dual_gpu_strict_matching_and_nvaccel_priority()
{
    MacOSIOAccelCandidate amd;
    amd.registry_entry_id = 1001;
    amd.io_class = "AMDRadeonX6000_AMDNV22GraphicsAccelerator";
    amd.is_nvaccel = false;
    amd.vendor_id = kMacOSPciVendorAMD;
    amd.device_id = 0x73dfu;
    amd.has_performance_stats = true;
    amd.stats = {
        { "Device Utilization %", 91.0 },
        { "Temperature(C)", 67.0 },
        { "Core Clock(MHz)", 2420.0 },
        { "Memory Clock(MHz)", 1000.0 },
        { "Total Power(W)", 168.0 },
        { "vramUsedBytes", 5.0 * kGiB },
        { "vramFreeBytes", 7.0 * kGiB },
    };

    MacOSIOAccelCandidate nv_generic_no_stats;
    nv_generic_no_stats.registry_entry_id = 2001;
    nv_generic_no_stats.io_class = "IOGraphicsAccelerator2";
    nv_generic_no_stats.is_nvaccel = false;
    nv_generic_no_stats.vendor_id = kMacOSPciVendorNVIDIA;
    nv_generic_no_stats.device_id = 0x2684u;
    nv_generic_no_stats.has_performance_stats = false;

    MacOSIOAccelCandidate nv_accel;
    nv_accel.registry_entry_id = 2002;
    nv_accel.io_class = "NVAccel";
    nv_accel.is_nvaccel = true;
    nv_accel.vendor_id = kMacOSPciVendorNVIDIA;
    nv_accel.device_id = 0x2684u;
    nv_accel.has_performance_stats = true;
    nv_accel.stats = {
        { "Device Utilization %", 54.0 },
        { "Temperature(C)", 61.0 },
        { "inUseVidMemoryBytes", 6.0 * kGiB },
        { "vramFreeBytes", 18.0 * kGiB },
    };

    const std::vector<MacOSIOAccelCandidate> dual = { amd, nv_generic_no_stats, nv_accel };

    // Selecting NVIDIA must prefer NVAccel over generic non-NVAccel service.
    const auto* picked_nv = select_macos_ioaccel_candidate(
        dual, kMacOSPciVendorNVIDIA, 0x2684u, /*require_stats=*/false);
    CHECK(picked_nv != nullptr);
    CHECK(picked_nv->registry_entry_id == 2002);
    CHECK(is_macos_nvaccel_candidate(*picked_nv));

    // Reading NVIDIA metrics must never leak AMD clocks/power/temp.
    gpu_metrics nv_metrics;
    CHECK(macos_gpu_copy_metrics_from_candidates(
        dual, kMacOSPciVendorNVIDIA, 0x2684u, nv_metrics));
    CHECK(nv_metrics.load == 54);
    CHECK(nv_metrics.temp == 61);
    CHECK(nv_metrics.CoreClock == -1);
    CHECK(nv_metrics.MemClock == -1);
    CHECK(nv_metrics.powerUsage < 0.0f);
    CHECK_NEAR(nv_metrics.sys_vram_used, 6.0, 1e-4);
    CHECK_NEAR(nv_metrics.memoryTotal, 24.0, 1e-4);

    // Reading AMD metrics must remain 100% identical to v0.1.2-macos.
    gpu_metrics amd_metrics;
    CHECK(macos_gpu_copy_metrics_from_candidates(
        dual, kMacOSPciVendorAMD, 0x73dfu, amd_metrics));
    CHECK(amd_metrics.load == 91);
    CHECK(amd_metrics.temp == 67);
    CHECK(amd_metrics.CoreClock == 2420);
    CHECK(amd_metrics.MemClock == 1000);
    CHECK_NEAR(amd_metrics.powerUsage, 168.0, 1e-4);
    CHECK_NEAR(amd_metrics.sys_vram_used, 5.0, 1e-4);
    CHECK_NEAR(amd_metrics.memoryTotal, 12.0, 1e-4);

    // Unknown device must NOT fall back to either AMD or NVIDIA card.
    gpu_metrics missing_metrics;
    CHECK(!macos_gpu_copy_metrics_from_candidates(
        dual, kMacOSPciVendorNVIDIA, 0x2704u, missing_metrics));
    CHECK(missing_metrics.load == -1);
    CHECK(missing_metrics.temp == -1);
    CHECK(missing_metrics.sys_vram_used < 0.0f);
    CHECK(!macos_gpu_hud_visibility(missing_metrics).show_gpu_row);
}

void test_amd_fallback_keys_parity()
{
    MacOSPerfStatsMap stats = {
        { "GPU Activity(%)", 48.0 },
        { "Temperature(C)", 52.0 },
        { "inUseVidMemoryBytes", 2.0 * kGiB },
        { "vramSizeBytes", 12.0 * kGiB },
    };
    gpu_metrics m;
    parse_macos_ioaccel_stats(kMacOSPciVendorAMD, stats, m);
    CHECK(m.load == 48);
    CHECK(m.temp == 52);
    CHECK_NEAR(m.sys_vram_used, 2.0, 1e-4);
    CHECK_NEAR(m.memoryTotal, 12.0, 1e-4);
}

} // namespace

int main()
{
    test_pci_id_decoding();
    test_nvidia_nvaccel_typical_turing_ampere_ada();
    test_nvidia_nvaccel_blackwell_and_invalid_temps();
    test_nvidia_nvaccel_missing_and_stale_metrics_no_fake_zeros();
    test_dual_gpu_strict_matching_and_nvaccel_priority();
    test_amd_fallback_keys_parity();

    if (g_failures > 0) {
        std::fprintf(stderr, "test_macos_gpu_telemetry: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("test_macos_gpu_telemetry: ALL PASS\n");
    return EXIT_SUCCESS;
}
