#include "macos_gpu_telemetry.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kBytesPerGiB = 1024.0 * 1024.0 * 1024.0;

bool find_finite_number(const MacOSPerfStatsMap& stats, const char* key, double& out)
{
    auto it = stats.find(key);
    if (it == stats.end() || !std::isfinite(it->second))
        return false;
    out = it->second;
    return true;
}

void parse_nvidia_nvaccel_stats(
    const MacOSPerfStatsMap& stats,
    gpu_metrics& metrics,
    MacOSGpuTelemetryMeta* meta
)
{
    double v = 0.0;

    // NVAccel publishes "Device Utilization %" and "GPU Core Utilization %"
    // from RM utilization queries, and removes them when sampling is stale.
    if (find_finite_number(stats, "Device Utilization %", v) ||
        find_finite_number(stats, "GPU Core Utilization %", v) ||
        find_finite_number(stats, "GPU Activity(%)", v)) {
        if (v >= 0.0) {
            metrics.load = std::clamp(static_cast<int>(std::lround(v)), 0, 100);
        }
    }

    // NVAccel publishes "Temperature(C)" only on architectures where TSENS
    // returns a valid reading inside 1..125 C. Blackwell (RTX 50 series) omits
    // the key entirely; invalid or missing values stay -1 so the HUD skips them.
    if (find_finite_number(stats, "Temperature(C)", v)) {
        const int temp_c = static_cast<int>(std::lround(v));
        if (temp_c >= kMacOSNVAccelTempMinC && temp_c <= kMacOSNVAccelTempMaxC) {
            metrics.temp = temp_c;
        }
    }

    // Forward-compatible parsing for optional telemetry keys that future
    // NVAccel versions may expose. Ignore non-positive clock/power placeholders
    // so unavailable sensors never turn into fake "0 MHz" or "0 W" readouts.
    if (find_finite_number(stats, "Core Clock(MHz)", v) && v > 0.0) {
        metrics.CoreClock = static_cast<int>(std::lround(v));
    }
    if (find_finite_number(stats, "Memory Clock(MHz)", v) && v > 0.0) {
        metrics.MemClock = static_cast<int>(std::lround(v));
    }
    if (find_finite_number(stats, "Total Power(W)", v) && v > 0.0) {
        metrics.powerUsage = static_cast<float>(v);
    }
    if (find_finite_number(stats, "Fan Speed(%)", v) && v >= 0.0 && v <= 100.0) {
        metrics.fan_speed = static_cast<int>(std::lround(v));
        metrics.fan_rpm = false;
    }

    // Parse GPU memory utilization percentage when present.
    // Upstream NVAccel maps this key to RM sample.fb (memory-controller bus
    // utilization %, not VRAM capacity occupancy), so keep it in metadata and
    // never fabricate VRAM GiB usage from it.
    double mem_util_pct = -1.0;
    const bool have_mem_util =
        find_finite_number(stats, "GPU Memory Utilization %", mem_util_pct) &&
        mem_util_pct >= 0.0 && mem_util_pct <= 100.0;
    if (meta) {
        meta->gpu_memory_utilization_percent =
            have_mem_util ? std::clamp(static_cast<int>(std::lround(mem_util_pct)), 0, 100) : -1;
    }

    // VRAM accounting: NVAccel inherits IOAcceleratorFamily2's
    // "inUseVidMemoryBytes" and "vramFreeBytes". Only compute GiB values from
    // genuine byte counters; leave metrics negative when counters are absent.
    double used = 0.0;
    double free_bytes = 0.0;
    double total = 0.0;
    bool have_used = find_finite_number(stats, "inUseVidMemoryBytes", used) ||
                     find_finite_number(stats, "vramUsedBytes", used);
    if (have_used && used < 0.0)
        have_used = false;
    bool have_free = find_finite_number(stats, "vramFreeBytes", free_bytes);
    if (have_free && free_bytes < 0.0)
        have_free = false;
    bool have_total = find_finite_number(stats, "vramSizeBytes", total) ||
                      find_finite_number(stats, "vramTotalBytes", total);
    if (have_total && total <= 0.0)
        have_total = false;

    if (!have_total && have_used && have_free && (used + free_bytes) > 0.0) {
        total = used + free_bytes;
        have_total = true;
    }

    if (!have_used && have_total && have_free && total >= free_bytes) {
        used = total - free_bytes;
        have_used = true;
    }

    if (have_used)
        metrics.sys_vram_used = static_cast<float>(std::max(0.0, used) / kBytesPerGiB);
    if (have_total)
        metrics.memoryTotal = static_cast<float>(std::max(0.0, total) / kBytesPerGiB);
}

void parse_generic_ioaccel_stats(const MacOSPerfStatsMap& stats, gpu_metrics& metrics)
{
    // Preserves v0.1.2-macos AMD (0x1002) and generic IOAccelerator parsing
    // identically so existing AMD telemetry remains 100% zero-regression.
    double v = 0.0;
    if (find_finite_number(stats, "Device Utilization %", v))
        metrics.load = static_cast<int>(v);
    else if (find_finite_number(stats, "GPU Activity(%)", v))
        metrics.load = static_cast<int>(v);
    if (find_finite_number(stats, "Temperature(C)", v))
        metrics.temp = static_cast<int>(v);
    if (find_finite_number(stats, "Core Clock(MHz)", v))
        metrics.CoreClock = static_cast<int>(v);
    if (find_finite_number(stats, "Memory Clock(MHz)", v))
        metrics.MemClock = static_cast<int>(v);
    if (find_finite_number(stats, "Total Power(W)", v))
        metrics.powerUsage = static_cast<float>(v);

    double used = 0.0;
    double free_bytes = 0.0;
    double total = 0.0;
    const bool have_used = find_finite_number(stats, "vramUsedBytes", used) ||
                           find_finite_number(stats, "inUseVidMemoryBytes", used);
    const bool have_free = find_finite_number(stats, "vramFreeBytes", free_bytes);
    const bool have_total = find_finite_number(stats, "vramSizeBytes", total) ||
                            find_finite_number(stats, "vramTotalBytes", total);
    if (have_used)
        metrics.sys_vram_used = static_cast<float>(std::max(0.0, used) / kBytesPerGiB);
    if (have_total)
        metrics.memoryTotal = static_cast<float>(std::max(0.0, total) / kBytesPerGiB);
    else if (have_used && have_free)
        metrics.memoryTotal = static_cast<float>(std::max(0.0, used + free_bytes) / kBytesPerGiB);
}

} // namespace

void reset_macos_gpu_metrics(gpu_metrics& metrics)
{
    // MangoHud treats negative values as unavailable and omits those rows.
    // Do not turn missing driver keys into zero-valued hardware telemetry.
    metrics.load = -1;
    metrics.temp = -1;
    metrics.junction_temp = -1;
    metrics.memory_temp = -1;
    metrics.sys_vram_used = -1.0f;
    metrics.proc_vram_used = -1.0f;
    metrics.memoryTotal = -1.0f;
    metrics.CoreClock = -1;
    metrics.MemClock = -1;
    metrics.powerUsage = -1.0f;
    metrics.powerLimit = -1.0f;
    metrics.fan_speed = -1;
    metrics.fan_rpm = false;
    metrics.voltage = -1;
}

bool decode_macos_pci_id_bytes(const uint8_t* bytes, size_t length, uint32_t& out)
{
    if (!bytes || length < 2)
        return false;
    if (length >= 4) {
        out = static_cast<uint32_t>(bytes[0]) |
              (static_cast<uint32_t>(bytes[1]) << 8) |
              (static_cast<uint32_t>(bytes[2]) << 16) |
              (static_cast<uint32_t>(bytes[3]) << 24);
    } else {
        out = static_cast<uint32_t>(bytes[0]) |
              (static_cast<uint32_t>(bytes[1]) << 8);
    }
    return true;
}

bool is_macos_nvaccel_candidate(const MacOSIOAccelCandidate& candidate)
{
    return candidate.is_nvaccel || candidate.io_class == "NVAccel";
}

const MacOSIOAccelCandidate* select_macos_ioaccel_candidate(
    const std::vector<MacOSIOAccelCandidate>& candidates,
    uint32_t vendor_id,
    uint32_t device_id,
    bool require_stats
)
{
    const MacOSIOAccelCandidate* best = nullptr;
    int best_rank = -1;

    for (const auto& candidate : candidates) {
        if (candidate.vendor_id != vendor_id || candidate.device_id != device_id)
            continue;
        if (require_stats && !candidate.has_performance_stats)
            continue;

        if (vendor_id != kMacOSPciVendorNVIDIA) {
            // Preserve exact first-match selection for AMD and other vendors.
            return &candidate;
        }

        // For NVIDIA (0x10de), prefer NVAccel entries (and entries with
        // PerformanceStatistics) when multiple matching services exist for the
        // same PCI vendor/device pair.
        int rank = 0;
        if (is_macos_nvaccel_candidate(candidate))
            rank += 2;
        if (candidate.has_performance_stats)
            rank += 1;

        if (rank > best_rank) {
            best = &candidate;
            best_rank = rank;
            if (best_rank == 3)
                break;
        }
    }

    return best;
}

void parse_macos_ioaccel_stats(
    uint32_t vendor_id,
    const MacOSPerfStatsMap& stats,
    gpu_metrics& metrics,
    MacOSGpuTelemetryMeta* meta
)
{
    reset_macos_gpu_metrics(metrics);
    if (meta)
        *meta = MacOSGpuTelemetryMeta {};

    if (vendor_id == kMacOSPciVendorNVIDIA) {
        parse_nvidia_nvaccel_stats(stats, metrics, meta);
    } else {
        parse_generic_ioaccel_stats(stats, metrics);
    }
}

bool macos_gpu_copy_metrics_from_candidates(
    const std::vector<MacOSIOAccelCandidate>& candidates,
    uint32_t vendor_id,
    uint32_t device_id,
    gpu_metrics& metrics,
    MacOSGpuTelemetryMeta* meta
)
{
    reset_macos_gpu_metrics(metrics);
    if (meta)
        *meta = MacOSGpuTelemetryMeta {};

    const auto* matched =
        select_macos_ioaccel_candidate(candidates, vendor_id, device_id, /*require_stats=*/true);
    if (!matched)
        return false;

    parse_macos_ioaccel_stats(vendor_id, matched->stats, metrics, meta);
    return true;
}

MacOSHudGpuVisibility macos_gpu_hud_visibility(const gpu_metrics& metrics)
{
    MacOSHudGpuVisibility vis;
    vis.show_load = metrics.load >= 0;
    vis.show_temp = metrics.temp >= 0;
    vis.show_fan = metrics.fan_speed >= 0;
    vis.show_core_clock = metrics.CoreClock >= 0;
    vis.show_power = metrics.powerUsage >= 0.0f;
    vis.show_efficiency = metrics.powerUsage > 0.0f;
    vis.show_voltage = metrics.voltage >= 0;
    vis.show_gpu_row = vis.show_load || vis.show_temp ||
                       metrics.junction_temp > -1 || vis.show_fan ||
                       vis.show_core_clock || vis.show_power ||
                       vis.show_efficiency || vis.show_voltage;
    vis.show_vram = metrics.sys_vram_used >= 0.0f;
    vis.show_mem_clock = metrics.MemClock >= 0;
    vis.show_vram_row = vis.show_vram || metrics.memory_temp > -1 || vis.show_mem_clock;
    return vis;
}
