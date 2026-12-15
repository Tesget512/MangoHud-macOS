#include "gpu.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#include <algorithm>
#include <memory>
#include <string>

namespace {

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
    // IOAccelerator is a display-class service below its PCI device in the
    // service plane. Walk upward so the match uses the same vendor/device
    // identifiers exposed by VkPhysicalDeviceProperties.
    io_registry_entry_t entry = 0;
    if (IORegistryEntryGetParentEntry(service, kIOServicePlane, &entry) != KERN_SUCCESS)
        return false;
    while (entry) {
        auto raw = property(entry, key);
        if (raw) {
            bool found = false;
            if (CFGetTypeID(raw) == CFDataGetTypeID() && CFDataGetLength((CFDataRef)raw) >= 4) {
                const UInt8* bytes = CFDataGetBytePtr((CFDataRef)raw);
                value = static_cast<uint32_t>(bytes[0]) |
                        (static_cast<uint32_t>(bytes[1]) << 8) |
                        (static_cast<uint32_t>(bytes[2]) << 16) |
                        (static_cast<uint32_t>(bytes[3]) << 24);
                found = true;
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
    return false;
}

bool copy_metrics_for(uint32_t vendor, uint32_t device, gpu_metrics& metrics)
{
    // MangoHud treats negative values as unavailable and omits those rows.
    // Do not turn missing driver keys into zero-valued hardware telemetry.
    metrics.load = -1;
    metrics.temp = -1;
    metrics.sys_vram_used = -1.0f;
    metrics.memoryTotal = -1.0f;
    metrics.CoreClock = -1;
    metrics.MemClock = -1;
    metrics.powerUsage = -1.0f;
    io_object_t iterator = 0;
    auto matching = IOServiceMatching("IOAccelerator");
    if (!matching || IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) != KERN_SUCCESS)
        return false;
    io_object_guard iter_guard;
    iter_guard.value = iterator;

    bool matched = false;
    io_object_t service = 0;
    while ((service = IOIteratorNext(iterator)) != 0) {
        io_object_guard service_guard;
        service_guard.value = service;
        uint32_t service_vendor = 0, service_device = 0;
        if (!pci_id(service, "vendor-id", service_vendor) ||
            !pci_id(service, "device-id", service_device) ||
            service_vendor != vendor || service_device != device)
            continue;

        auto stats_ref = property(service, "PerformanceStatistics");
        if (!stats_ref)
            continue;
        std::unique_ptr<const void, decltype(&CFRelease)> stats_owner(stats_ref, CFRelease);
        if (CFGetTypeID(stats_ref) != CFDictionaryGetTypeID())
            continue;
        auto stats = static_cast<CFDictionaryRef>(stats_ref);
        double v = 0;
        if (number(stats, "Device Utilization %", v))
            metrics.load = static_cast<int>(v);
        else if (number(stats, "GPU Activity(%)", v))
            metrics.load = static_cast<int>(v);
        if (number(stats, "Temperature(C)", v))
            metrics.temp = static_cast<int>(v);
        if (number(stats, "Core Clock(MHz)", v))
            metrics.CoreClock = static_cast<int>(v);
        if (number(stats, "Memory Clock(MHz)", v))
            metrics.MemClock = static_cast<int>(v);
        if (number(stats, "Total Power(W)", v))
            metrics.powerUsage = static_cast<float>(v);

        double used = 0, free = 0, total = 0;
        const bool have_used = number(stats, "vramUsedBytes", used) ||
                               number(stats, "inUseVidMemoryBytes", used);
        const bool have_free = number(stats, "vramFreeBytes", free);
        const bool have_total = number(stats, "vramSizeBytes", total) ||
                                number(stats, "vramTotalBytes", total);
        if (have_used)
            metrics.sys_vram_used = static_cast<float>(std::max(0.0, used) / (1024.0 * 1024.0 * 1024.0));
        if (have_total)
            metrics.memoryTotal = static_cast<float>(std::max(0.0, total) / (1024.0 * 1024.0 * 1024.0));
        else if (have_used && have_free)
            metrics.memoryTotal = static_cast<float>(std::max(0.0, used + free) / (1024.0 * 1024.0 * 1024.0));
        // PCI IDs identify a model, not an individual board. If a host has
        // multiple identical adapters, this registry interface cannot
        // disambiguate them; the first matching service is the best available
        // association until Vulkan exposes a stable registry-path mapping.
        matched = true;
        break;
    }
    return matched;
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

    io_object_t iterator = 0;
    auto matching = IOServiceMatching("IOAccelerator");
    if (!matching || IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) != KERN_SUCCESS)
        return;
    io_object_guard iter_guard;
    iter_guard.value = iterator;
    io_object_t service = 0;
    while ((service = IOIteratorNext(iterator)) != 0) {
        io_object_guard service_guard;
        service_guard.value = service;
        uint32_t v = 0, d = 0;
        if (pci_id(service, "vendor-id", v) && pci_id(service, "device-id", d) &&
            v == vendor_id && d == device_id) {
            auto gpu = std::make_shared<GPU>("IOAccelerator", vendor_id, device_id,
                                             "", "macOS");
            gpu->is_active = true;
            gpu->metrics.load = -1;
            gpu->metrics.temp = -1;
            gpu->metrics.junction_temp = -1;
            gpu->metrics.memory_temp = -1;
            gpu->metrics.sys_vram_used = -1;
            gpu->metrics.memoryTotal = -1;
            gpu->metrics.MemClock = -1;
            gpu->metrics.CoreClock = -1;
            gpu->metrics.powerUsage = -1;
            gpus->available_gpus.push_back(std::move(gpu));
            break;
        }
    }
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
