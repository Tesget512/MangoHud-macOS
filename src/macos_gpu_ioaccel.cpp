#include "gpu.h"
#include "macos_gpu_telemetry.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

constexpr const char* kTrackedPerfStatKeys[] = {
    "Device Utilization %",
    "GPU Core Utilization %",
    "GPU Activity(%)",
    "GPU Memory Utilization %",
    "Temperature(C)",
    "Core Clock(MHz)",
    "Memory Clock(MHz)",
    "Total Power(W)",
    "Fan Speed(%)",
    "vramUsedBytes",
    "inUseVidMemoryBytes",
    "vramFreeBytes",
    "vramSizeBytes",
    "vramTotalBytes",
};

struct io_object_guard {
    io_object_t value = 0;
    ~io_object_guard() { if (value) IOObjectRelease(value); }
    io_object_guard(const io_object_guard&) = delete;
    io_object_guard& operator=(const io_object_guard&) = delete;
    io_object_guard() = default;
};

CFTypeRef property(io_registry_entry_t entry, const char* key)
{
    auto key_ref = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
    if (!key_ref)
        return nullptr;
    CFTypeRef value = IORegistryEntryCreateCFProperty(entry, key_ref, kCFAllocatorDefault, 0);
    CFRelease(key_ref);
    return value;
}

bool number(CFDictionaryRef dict, const char* key, double& out)
{
    auto key_ref = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
    if (!key_ref)
        return false;
    auto value = static_cast<CFTypeRef>(CFDictionaryGetValue(dict, key_ref));
    CFRelease(key_ref);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID())
        return false;
    return CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberDoubleType, &out);
}

bool pci_id(io_registry_entry_t service, const char* key, uint32_t& value)
{
    // IOAccelerator (including NullMoth NVAccel) sits below its IOPCIDevice
    // in the service plane. Check the service first and walk upward so the
    // match uses the exact PCI vendor/device IDs from VkPhysicalDeviceProperties.
    if (!service || IOObjectRetain(service) != KERN_SUCCESS)
        return false;
    io_registry_entry_t entry = service;
    constexpr int kMaxParentWalkDepth = 16;
    for (int depth = 0; entry && depth < kMaxParentWalkDepth; ++depth) {
        auto raw = property(entry, key);
        if (raw) {
            bool found = false;
            if (CFGetTypeID(raw) == CFDataGetTypeID()) {
                const CFIndex len = CFDataGetLength(static_cast<CFDataRef>(raw));
                if (len >= 2) {
                    const UInt8* bytes = CFDataGetBytePtr(static_cast<CFDataRef>(raw));
                    found = decode_macos_pci_id_bytes(bytes, static_cast<size_t>(len), value);
                }
            } else if (CFGetTypeID(raw) == CFNumberGetTypeID()) {
                int32_t n = 0;
                found = CFNumberGetValue((CFNumberRef)raw, kCFNumberSInt32Type, &n);
                value = static_cast<uint32_t>(n);
            }
            CFRelease(raw);
            if (found) {
                IOObjectRelease(entry);
                return true;
            }
        }
        io_registry_entry_t next = 0;
        kern_return_t result = IORegistryEntryGetParentEntry(entry, kIOServicePlane, &next);
        IOObjectRelease(entry);
        entry = 0;
        if (result != KERN_SUCCESS)
            break;
        entry = next;
    }
    if (entry)
        IOObjectRelease(entry);
    return false;
}

void extract_perf_stats(CFDictionaryRef stats, MacOSPerfStatsMap& out)
{
    for (const char* key : kTrackedPerfStatKeys) {
        double v = 0.0;
        if (number(stats, key, v))
            out.emplace(key, v);
    }
}

void collect_matching_services(
    const char* service_class,
    uint32_t target_vendor,
    uint32_t target_device,
    bool read_stats_values,
    std::unordered_set<uint64_t>& seen_entry_ids,
    std::vector<MacOSIOAccelCandidate>& candidates
)
{
    io_object_t iterator = 0;
    auto matching = IOServiceMatching(service_class);
    if (!matching || IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) != KERN_SUCCESS)
        return;
    io_object_guard iter_guard;
    iter_guard.value = iterator;

    io_object_t service = 0;
    while ((service = IOIteratorNext(iterator)) != 0) {
        io_object_guard service_guard;
        service_guard.value = service;

        uint64_t entry_id = 0;
        if (IORegistryEntryGetRegistryEntryID(service, &entry_id) == KERN_SUCCESS) {
            if (!seen_entry_ids.insert(entry_id).second)
                continue;
        }

        uint32_t service_vendor = 0;
        uint32_t service_device = 0;
        if (!pci_id(service, "vendor-id", service_vendor) ||
            !pci_id(service, "device-id", service_device))
            continue;

        MacOSIOAccelCandidate candidate;
        candidate.registry_entry_id = entry_id;
        io_name_t class_name = {};
        if (IOObjectGetClass(service, class_name) == KERN_SUCCESS)
            candidate.io_class = class_name;
        candidate.is_nvaccel = IOObjectConformsTo(service, "NVAccel") != 0 ||
                               candidate.io_class == "NVAccel";
        candidate.vendor_id = service_vendor;
        candidate.device_id = service_device;

        auto stats_ref = property(service, "PerformanceStatistics");
        if (stats_ref) {
            std::unique_ptr<const void, decltype(&CFRelease)> stats_owner(stats_ref, CFRelease);
            if (CFGetTypeID(stats_ref) == CFDictionaryGetTypeID()) {
                candidate.has_performance_stats = true;
                if (read_stats_values &&
                    service_vendor == target_vendor &&
                    service_device == target_device) {
                    extract_perf_stats(static_cast<CFDictionaryRef>(stats_ref), candidate.stats);
                }
            }
        }

        candidates.push_back(std::move(candidate));
    }
}

std::vector<MacOSIOAccelCandidate> enumerate_ioaccel_candidates(
    uint32_t target_vendor,
    uint32_t target_device,
    bool read_stats_values
)
{
    std::vector<MacOSIOAccelCandidate> candidates;
    std::unordered_set<uint64_t> seen_entry_ids;
    collect_matching_services("IOAccelerator", target_vendor, target_device,
                              read_stats_values, seen_entry_ids, candidates);
    if (target_vendor == kMacOSPciVendorNVIDIA) {
        collect_matching_services("NVAccel", target_vendor, target_device,
                                  read_stats_values, seen_entry_ids, candidates);
    }
    return candidates;
}

bool copy_metrics_for(uint32_t vendor, uint32_t device, gpu_metrics& metrics)
{
    const auto candidates = enumerate_ioaccel_candidates(vendor, device, /*read_stats_values=*/true);
    // PCI IDs identify a model, not an individual board. Strict (vendor, device)
    // matching prevents cross-card mixups on dual-GPU (AMD + NVIDIA) hosts.
    return macos_gpu_copy_metrics_from_candidates(candidates, vendor, device, metrics);
}

} // namespace

bool macos_gpu_copy_metrics(uint32_t vendor_id, uint32_t device_id, gpu_metrics& metrics)
{
    return copy_metrics_for(vendor_id, device_id, metrics);
}

void macos_gpu_select_device(uint32_t vendor_id, uint32_t device_id)
{
    if (!gpus)
        gpus = std::make_unique<GPUS>();
    std::lock_guard<std::mutex> lock(gpus->mutex);
    gpus->available_gpus.clear();

    const auto candidates =
        enumerate_ioaccel_candidates(vendor_id, device_id, /*read_stats_values=*/false);
    const auto* matched =
        select_macos_ioaccel_candidate(candidates, vendor_id, device_id, /*require_stats=*/false);
    if (!matched)
        return;

    const std::string driver_name = is_macos_nvaccel_candidate(*matched) ? "NVAccel" : "macOS";
    auto gpu = std::make_shared<GPU>("IOAccelerator", vendor_id, device_id,
                                     "", driver_name);
    gpu->is_active = true;
    reset_macos_gpu_metrics(gpu->metrics);
    gpus->available_gpus.push_back(std::move(gpu));
}

GPUS::GPUS(const overlay_params*) {}

std::shared_ptr<const overlay_params> GPUS::params()
{
    return get_params();
}

bool GPU::is_steam_frame() { return false; }

std::string GPU::gpu_text()
{
    const auto selected = gpus ? gpus->selected_gpus() : std::vector<std::shared_ptr<GPU>> {};
    if (selected.size() == 1 && !gpus->params()->gpu_text.empty())
        return gpus->params()->gpu_text.front();
    return "GPU";
}

std::string GPU::vram_text() { return "VRAM"; }

void getNvidiaGpuInfo(const overlay_params&) {}
void getAmdGpuInfo() {}
void getIntelGpuInfo() {}
bool checkNvidia(const char*) { return false; }
void nvapi_util() {}
bool checkNVAPI() { return false; }
