#pragma once
#ifndef MANGOHUD_NOTIFY_H
#define MANGOHUD_NOTIFY_H

#include <thread>
#include <mutex>
#include <atomic>
#include "overlay_params.h"

struct notify_thread
{
    ~notify_thread();

    int fd = -1, wd = -1;
    overlay_params *params = nullptr;
    std::atomic_bool quit = false;
    std::atomic_bool reload_pending = false;
    std::mutex mutex;
    std::thread thread;

    bool consume_reload_pending() {
        return reload_pending.exchange(false, std::memory_order_acq_rel);
    }
};

bool start_notifier(notify_thread& nt);

#endif //MANGOHUD_NOTIFY_H
