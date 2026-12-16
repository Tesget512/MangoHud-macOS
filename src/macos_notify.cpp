#include "notify.h"

#include <chrono>
#include <cstdlib>
#include <string>
#include <sys/stat.h>

#include <spdlog/spdlog.h>
#include "file_utils.h"

namespace {

struct file_stamp {
    bool exists = false;
    time_t mtime_sec = 0;
    long mtime_nsec = 0;
    off_t size = 0;
    ino_t ino = 0;

    bool operator!=(const file_stamp& other) const {
        return exists != other.exists ||
               mtime_sec != other.mtime_sec ||
               mtime_nsec != other.mtime_nsec ||
               size != other.size ||
               ino != other.ino;
    }
};

file_stamp stat_config(const std::string& path)
{
    file_stamp stamp {};
    if (path.empty())
        return stamp;
    struct stat st {};
    if (stat(path.c_str(), &st) != 0)
        return stamp;
    stamp.exists = true;
    stamp.mtime_sec = st.st_mtimespec.tv_sec;
    stamp.mtime_nsec = st.st_mtimespec.tv_nsec;
    stamp.size = st.st_size;
    stamp.ino = st.st_ino;
    return stamp;
}

std::string resolve_watch_path(const overlay_params* params)
{
    if (const char* env_file = std::getenv("MANGOHUD_CONFIGFILE"); env_file && *env_file)
        return std::string(env_file);
    if (params && !params->config_file_path.empty())
        return params->config_file_path;
    const std::string cfg_dir = get_config_dir();
    if (!cfg_dir.empty())
        return cfg_dir + "/MangoHud/MangoHud.conf";
    return {};
}

void poll_config_file(notify_thread* nt, std::string watch_path)
{
    file_stamp last_stamp = stat_config(watch_path);
    SPDLOG_DEBUG("macOS config watcher started for '{}' (exists={})", watch_path, last_stamp.exists);

    constexpr int poll_interval_ms = 300;
    constexpr int sleep_slice_ms = 50;
    int elapsed_ms = 0;

    while (!nt->quit.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_slice_ms));
        elapsed_ms += sleep_slice_ms;
        if (elapsed_ms < poll_interval_ms)
            continue;
        elapsed_ms = 0;

        file_stamp current = stat_config(watch_path);
        if (current != last_stamp) {
            last_stamp = current;
            if (current.exists) {
                SPDLOG_DEBUG("macOS config file changed: '{}'", watch_path);
                nt->reload_pending.store(true, std::memory_order_release);
            }
        }
    }
}

} // namespace

notify_thread::~notify_thread()
{
    quit.store(true, std::memory_order_release);
    if (thread.joinable())
        thread.join();
    fd = -1;
    wd = -1;
}

bool start_notifier(notify_thread& nt)
{
    if (!nt.params)
        return false;
    const std::string watch_path = resolve_watch_path(nt.params);
    if (watch_path.empty())
        return false;

    nt.quit.store(true, std::memory_order_release);
    if (nt.thread.joinable())
        nt.thread.join();

    nt.quit.store(false, std::memory_order_release);
    nt.reload_pending.store(false, std::memory_order_release);
    nt.thread = std::thread(poll_config_file, &nt, watch_path);
    return true;
}
