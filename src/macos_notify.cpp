#include "notify.h"

notify_thread::~notify_thread()
{
    quit.store(true);
    if (thread.joinable())
        thread.join();
    fd = -1;
    wd = -1;
}

bool start_notifier(notify_thread&)
{
    // The Linux inotify implementation is not available on Darwin. Config
    // reload remains available through the configured in-process hotkey.
    return false;
}
