#pragma once
#ifndef MANGOHUD_TIMING_HPP
#define MANGOHUD_TIMING_HPP

#include <chrono>
#include <thread>

#if defined(__APPLE__) || defined(__linux__)
#include <pthread.h>
#endif

#include "mesa/util/os_time.h"

class MesaClock {
public:
    using rep = int64_t;
    using period = std::nano;
    using duration = std::chrono::duration<rep, period>;
    using time_point = std::chrono::time_point<MesaClock>;
    const static bool is_steady = true;
    static time_point now() noexcept {
        return time_point(duration(os_time_get_nano()));
    }
};

using Clock = MesaClock;

static inline void mango_set_thread_name(std::thread& thread, const char* name) {
#ifdef __APPLE__
    (void)thread;
    pthread_setname_np(name);
#elif defined(__linux__)
    pthread_setname_np(thread.native_handle(), name);
#else
    (void)thread;
    (void)name;
#endif
}

#endif //MANGOHUD_TIMING_HPP
