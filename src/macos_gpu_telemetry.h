#pragma once
#ifndef MANGOHUD_MACOS_GPU_TELEMETRY_H
#define MANGOHUD_MACOS_GPU_TELEMETRY_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "gpu_metrics_util.h"

static constexpr uint32_t kMacOSPciVendorAMD = 0x1002u;
static constexpr uint32_t kMacOSPciVendorNVIDIA = 0x10deu;

// NVAccel publishes TSENS temperature only within 1..125 C (see NullMoth
// NVAccel::sampleTemperature); values outside this range or missing keys
// (e.g. Blackwell / RTX 50 series) must be treated as unavailable.
static constexpr int kMacOSNVAccelTempMinC = 1;
static constexpr int kMacOSNVAccelTempMaxC = 125;

using MacOSPerfStatsMap = std::unordered_map<std::string, double>;

struct MacOSIOAccelCandidate {
    uint64_t registry_entry_id = 0;
    std::string io_class;
    bool is_nvaccel = false;
    uint32_t vendor_id = 0;
    uint32_t device_id = 0;
    bool has_performance_stats = false;
    MacOSPerfStatsMap stats;
};

struct MacOSGpuTelemetryMeta {
    int gpu_memory_utilization_percent = -1;
};

struct MacOSHudGpuVisibility {
    bool show_gpu_row = false;
    bool show_load = false;
    bool show_temp = false;
    bool show_fan = false;
    bool show_core_clock = false;
    bool show_power = false;
    bool show_efficiency = false;
    bool show_voltage = false;
    bool show_vram_row = false;
    bool show_vram = false;
    bool show_mem_clock = false;
};

// Resets every macOS-polled GPU metric field to its negative unavailable
// sentinel so missing IOKit keys never render as fake zero values.
void reset_macos_gpu_metrics(gpu_metrics& metrics);

// Decodes a little-endian PCI vendor-id / device-id property payload
// (standard 4-byte macOS IOPCIDevice CFData or 2-byte fallback).
bool decode_macos_pci_id_bytes(const uint8_t* bytes, size_t length, uint32_t& out);

// Returns true when a candidate represents the NullMoth NVAccel service class.
bool is_macos_nvaccel_candidate(const MacOSIOAccelCandidate& candidate);

// Strictly selects the IOAccelerator candidate matching the Vulkan physical
// device's (vendor_id, device_id) without cross-vendor or cross-device fallback.
const MacOSIOAccelCandidate* select_macos_ioaccel_candidate(
    const std::vector<MacOSIOAccelCandidate>& candidates,
    uint32_t vendor_id,
    uint32_t device_id,
    bool require_stats
);

// Parses a macOS IOAccelerator PerformanceStatistics snapshot into gpu_metrics.
// AMD (0x1002) keeps v0.1.2-macos semantics unchanged; NVIDIA (0x10de) applies
// NVAccel validation and unavailable-field preservation.
void parse_macos_ioaccel_stats(
    uint32_t vendor_id,
    const MacOSPerfStatsMap& stats,
    gpu_metrics& metrics,
    MacOSGpuTelemetryMeta* meta = nullptr
);

// Combines strict candidate matching and vendor-aware statistics parsing.
bool macos_gpu_copy_metrics_from_candidates(
    const std::vector<MacOSIOAccelCandidate>& candidates,
    uint32_t vendor_id,
    uint32_t device_id,
    gpu_metrics& metrics,
    MacOSGpuTelemetryMeta* meta = nullptr
);

// Mirrors the HUD visibility predicates in src/hud_elements.cpp so unit tests
// can verify that missing NVAccel fields are skipped instead of rendering 0s.
MacOSHudGpuVisibility macos_gpu_hud_visibility(const gpu_metrics& metrics);

#endif // MANGOHUD_MACOS_GPU_TELEMETRY_H
