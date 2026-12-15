#include "cpu.h"
#include "memory.h"

#include <algorithm>
#include <cerrno>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/host_info.h>
#include <mach/task_info.h>
#include <libproc.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>

#include <spdlog/spdlog.h>

#include <array>
#include <limits>
#include <string>
#include <vector>

namespace {

std::vector<std::array<uint64_t, CPU_STATE_MAX>> previous_cpu_ticks;
std::array<uint64_t, CPU_STATE_MAX> previous_total_ticks {};
bool have_cpu_sample = false;

bool read_cpu_ticks(std::vector<std::array<uint64_t, CPU_STATE_MAX>>& ticks)
{
    natural_t cpu_count = 0;
    processor_info_array_t info = nullptr;
    mach_msg_type_number_t info_count = 0;
    const kern_return_t result = host_processor_info(
        mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &cpu_count, &info, &info_count);
    if (result != KERN_SUCCESS || info == nullptr) {
        SPDLOG_ERROR("host_processor_info failed: {}", result);
        return false;
    }

    ticks.assign(cpu_count, {});
    const auto* states = reinterpret_cast<const integer_t*>(info);
    for (natural_t cpu = 0; cpu < cpu_count; ++cpu) {
        for (int state = 0; state < CPU_STATE_MAX; ++state)
            ticks[cpu][state] = static_cast<uint32_t>(
                states[cpu * CPU_STATE_MAX + state]);
    }

    const auto bytes = static_cast<vm_size_t>(info_count) * sizeof(integer_t);
    const kern_return_t dealloc_result = vm_deallocate(
        mach_task_self(), reinterpret_cast<vm_address_t>(info), bytes);
    if (dealloc_result != KERN_SUCCESS)
        SPDLOG_ERROR("vm_deallocate for processor info failed: {}", dealloc_result);
    return true;
}

float busy_percent(const std::array<uint64_t, CPU_STATE_MAX>& now,
                   const std::array<uint64_t, CPU_STATE_MAX>& before)
{
    uint64_t total = 0;
    uint64_t idle = 0;
    for (int state = 0; state < CPU_STATE_MAX; ++state) {
        // host_processor_info exposes 32-bit counters; unsigned subtraction
        // preserves the elapsed ticks when a counter wraps.
        const uint64_t delta = static_cast<uint32_t>(now[state]) -
                               static_cast<uint32_t>(before[state]);
        total += delta;
        // Aggregate all logical CPUs for the total; per-core percentages use
        // the same interval and counters independently.
        if (state == CPU_STATE_IDLE)
            idle += delta;
    }
    if (total == 0)
        return 0.0f;
    return std::clamp(100.0f * static_cast<float>(total - idle) /
                      static_cast<float>(total), 0.0f, 100.0f);
}

uint64_t sysctl_u64(const char* key)
{
    uint64_t value = 0;
    size_t size = sizeof(value);
    if (sysctlbyname(key, &value, &size, nullptr, 0) != 0 ||
        size != sizeof(value))
        return 0;
    return value;
}

std::string cpu_model()
{
    char value[256] {};
    size_t size = sizeof(value);
    if (sysctlbyname("machdep.cpu.brand_string", value, &size, nullptr, 0) != 0 ||
        size == 0)
        return {};
    value[sizeof(value) - 1] = '\0';
    return value;
}

} // namespace

CPUStats cpuStats;

CPUStats::CPUStats() = default;
CPUStats::~CPUStats() = default;

bool CPUStats::Init()
{
    if (m_inited)
        return true;

    std::vector<std::array<uint64_t, CPU_STATE_MAX>> ticks;
    if (!read_cpu_ticks(ticks) || ticks.empty())
        return false;

    previous_cpu_ticks = ticks;
    previous_total_ticks.fill(0);
    for (const auto& cpu : ticks) {
        for (int state = 0; state < CPU_STATE_MAX; ++state)
            previous_total_ticks[state] += cpu[state];
    }

    m_cpuData.assign(ticks.size(), CPUData {});
    for (size_t i = 0; i < m_cpuData.size(); ++i) {
        m_cpuData[i].cpu_id = static_cast<int>(i);
        m_cpuData[i].label = "CPU";
        m_cpuData[i].temp = -1;
        // Public Mach CPU-load samples contain utilization counters only.
        // Keep live frequency unavailable instead of presenting the nominal
        // hw.cpufrequency value as a dynamic per-core reading.
        m_cpuData[i].mhz = -1;
        m_cpuData[i].cpu_mhz = -1;
    }
    m_cpuDataTotal = CPUData {};
    m_cpuDataTotal.temp = -1;
    m_cpuDataTotal.mhz = -1;
    m_cpuDataTotal.cpu_mhz = -1;
    m_cpuDataTotal.label = cpu_model();
    have_cpu_sample = true;
    m_inited = true;
    m_updatedCPUs = true;
    return true;
}

bool CPUStats::Reinit()
{
    m_inited = false;
    have_cpu_sample = false;
    previous_cpu_ticks.clear();
    previous_total_ticks.fill(0);
    return Init();
}

bool CPUStats::UpdateCPUData()
{
    if (!m_inited && !Init())
        return false;

    std::vector<std::array<uint64_t, CPU_STATE_MAX>> ticks;
    if (!read_cpu_ticks(ticks) || ticks.size() != m_cpuData.size()) {
        m_updatedCPUs = false;
        return false;
    }

    std::array<uint64_t, CPU_STATE_MAX> total {};
    for (size_t i = 0; i < ticks.size(); ++i) {
        for (int state = 0; state < CPU_STATE_MAX; ++state)
            total[state] += ticks[i][state];
        m_cpuData[i].percent = have_cpu_sample
            ? busy_percent(ticks[i], previous_cpu_ticks[i]) : 0.0f;
        m_cpuData[i].max_core_load = m_cpuData[i].percent;
        m_cpuData[i].temp = -1;
        m_cpuData[i].mhz = -1;
        m_cpuData[i].cpu_mhz = -1;
    }

    m_cpuDataTotal.percent = have_cpu_sample
        ? busy_percent(total, previous_total_ticks) : 0.0f;
    m_cpuDataTotal.max_core_load = 0.0f;
    for (const auto& cpu : m_cpuData)
        m_cpuDataTotal.max_core_load = std::max(m_cpuDataTotal.max_core_load, cpu.percent);
    m_cpuDataTotal.temp = -1;
    m_cpuDataTotal.mhz = -1;
    m_cpuDataTotal.cpu_mhz = -1;
    m_cpuDataTotal.label = cpu_model();

    previous_cpu_ticks = std::move(ticks);
    previous_total_ticks = total;
    have_cpu_sample = true;
    m_updatedCPUs = true;
    return true;
}

bool CPUStats::UpdateCoreMhz() { return false; }
bool CPUStats::UpdateCpuTemp() { return false; }
bool CPUStats::UpdateCpuPower() { return false; }
bool CPUStats::UpdatePlatformFanSpeed() { return false; }
bool CPUStats::ReadcpuTempFile(int& temp) { temp = -1; return false; }
bool CPUStats::GetCpuFile() { return false; }
bool CPUStats::InitCpuPowerData() { return false; }
void CPUStats::get_cpu_cores_types() {}
void CPUStats::get_cpu_cores_types_intel() {}
void CPUStats::get_cpu_cores_types_arm() {}

float memused = 0.0f;
float memmax = 0.0f;
float swapused = 0.0f;
int mem_temp = -1;
uint64_t proc_mem_resident = 0;
uint64_t proc_mem_shared = 0;
uint64_t proc_mem_virt = 0;
uint64_t cgroup_mem_used = 0;

void update_meminfo()
{
    const uint64_t total = sysctl_u64("hw.memsize");
    if (total == 0) {
        SPDLOG_ERROR("sysctl hw.memsize did not return a value");
        return;
    }

    vm_statistics64_data_t stats {};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    const kern_return_t result = host_statistics64(
        mach_host_self(), HOST_VM_INFO64,
        reinterpret_cast<host_info64_t>(&stats), &count);
    if (result != KERN_SUCCESS) {
        SPDLOG_ERROR("host_statistics64 failed: {}", result);
        return;
    }

    const uint64_t page_size = static_cast<uint64_t>(vm_page_size);
    // Count free and readily reclaimable pages as available, matching the
    // pressure-oriented macOS memory view rather than labeling cached pages
    // as permanently occupied application memory.
    const uint64_t reclaimable_pages =
        static_cast<uint64_t>(stats.free_count) +
        static_cast<uint64_t>(stats.inactive_count) +
        static_cast<uint64_t>(stats.speculative_count);
    const uint64_t available = std::min(total, reclaimable_pages * page_size);
    memmax = static_cast<float>(total) / (1024.0f * 1024.0f * 1024.0f);
    memused = static_cast<float>(total - available) /
              (1024.0f * 1024.0f * 1024.0f);
}

void update_mem_temp() { mem_temp = -1; }

void update_procmem()
{
    struct proc_taskinfo info {};
    const int result = proc_pidinfo(getpid(), PROC_PIDTASKINFO, 0,
                                    &info, sizeof(info));
    if (result != sizeof(info)) {
        SPDLOG_ERROR("proc_pidinfo(PROC_PIDTASKINFO) failed: {}", result);
        return;
    }
    proc_mem_resident = info.pti_resident_size;
    proc_mem_virt = info.pti_virtual_size;
    // macOS PROC_PIDTASKINFO does not expose shared resident memory.
}

void update_cgroup_mem() { cgroup_mem_used = 0; }
