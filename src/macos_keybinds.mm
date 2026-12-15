#import <AppKit/AppKit.h>
#import <dispatch/dispatch.h>

#include "macos_keybinds.h"

#include <mutex>
#include <set>
#include <atomic>

namespace {

constexpr MangoHudKeySym XK_BACKSPACE = 0xff08;
constexpr MangoHudKeySym XK_TAB = 0xff09;
constexpr MangoHudKeySym XK_RETURN = 0xff0d;
constexpr MangoHudKeySym XK_ESCAPE = 0xff1b;
constexpr MangoHudKeySym XK_DELETE = 0xffff;
constexpr MangoHudKeySym XK_HOME = 0xff50;
constexpr MangoHudKeySym XK_LEFT = 0xff51;
constexpr MangoHudKeySym XK_UP = 0xff52;
constexpr MangoHudKeySym XK_RIGHT = 0xff53;
constexpr MangoHudKeySym XK_DOWN = 0xff54;
constexpr MangoHudKeySym XK_PAGE_UP = 0xff55;
constexpr MangoHudKeySym XK_PAGE_DOWN = 0xff56;
constexpr MangoHudKeySym XK_END = 0xff57;
constexpr MangoHudKeySym XK_SHIFT_L = 0xffe1;
constexpr MangoHudKeySym XK_SHIFT_R = 0xffe2;
constexpr MangoHudKeySym XK_CONTROL_L = 0xffe3;
constexpr MangoHudKeySym XK_CONTROL_R = 0xffe4;
constexpr MangoHudKeySym XK_CAPS_LOCK = 0xffe5;
constexpr MangoHudKeySym XK_ALT_L = 0xffe9;
constexpr MangoHudKeySym XK_ALT_R = 0xffea;
constexpr MangoHudKeySym XK_SUPER_L = 0xffeb;
constexpr MangoHudKeySym XK_SUPER_R = 0xffec;
constexpr MangoHudKeySym XK_F1 = 0xffbe;

std::mutex state_mutex;
std::set<MangoHudKeySym> pressed_keys;
std::atomic<bool> monitor_installed {false};
std::atomic<bool> install_scheduled {false};
id local_monitor = nil;

// AppKit reports physical key positions. Mapping those positions preserves the
// existing XKB-style shortcut configuration on the supported ANSI layout.
MangoHudKeySym keycode_to_keysym(unsigned short code) {
    switch (code) {
    case 56: return XK_SHIFT_L;
    case 60: return XK_SHIFT_R;
    case 59: return XK_CONTROL_L;
    case 62: return XK_CONTROL_R;
    case 58: return XK_ALT_L;
    case 61: return XK_ALT_R;
    case 55: return XK_SUPER_L;
    case 54: return XK_SUPER_R;
    case 57: return XK_CAPS_LOCK;
    case 0: return 'a'; case 1: return 's'; case 2: return 'd'; case 3: return 'f';
    case 4: return 'h'; case 5: return 'g'; case 6: return 'z'; case 7: return 'x';
    case 8: return 'c'; case 9: return 'v'; case 11: return 'b'; case 12: return 'q';
    case 13: return 'w'; case 14: return 'e'; case 15: return 'r'; case 16: return 'y';
    case 17: return 't'; case 31: return 'o'; case 32: return 'u'; case 34: return 'i';
    case 35: return 'p'; case 37: return 'l'; case 38: return 'j'; case 40: return 'k';
    case 45: return 'n'; case 46: return 'm';
    case 18: return '1'; case 19: return '2'; case 20: return '3'; case 21: return '4';
    case 23: return '5'; case 22: return '6'; case 26: return '7'; case 28: return '8';
    case 25: return '9'; case 29: return '0';
    case 49: return ' ';
    case 36: return XK_RETURN;
    case 48: return XK_TAB;
    case 51: return XK_BACKSPACE;
    case 53: return XK_ESCAPE;
    case 115: return XK_HOME;
    case 116: return XK_PAGE_UP;
    case 117: return XK_DELETE;
    case 119: return XK_END;
    case 121: return XK_PAGE_DOWN;
    case 123: return XK_LEFT;
    case 124: return XK_RIGHT;
    case 125: return XK_DOWN;
    case 126: return XK_UP;
    case 122: return XK_F1 + 0;
    case 120: return XK_F1 + 1;
    case 99: return XK_F1 + 2;
    case 118: return XK_F1 + 3;
    case 96: return XK_F1 + 4;
    case 97: return XK_F1 + 5;
    case 98: return XK_F1 + 6;
    case 100: return XK_F1 + 7;
    case 101: return XK_F1 + 8;
    case 109: return XK_F1 + 9;
    case 103: return XK_F1 + 10;
    case 111: return XK_F1 + 11;
    default: return 0;
    }
}

void set_key(MangoHudKeySym key, bool down) {
    if (key == 0)
        return;
    std::lock_guard<std::mutex> lock(state_mutex);
    if (down)
        pressed_keys.insert(key);
    else
        pressed_keys.erase(key);
}

void clear_pressed_keys()
{
    std::lock_guard<std::mutex> lock(state_mutex);
    pressed_keys.clear();
}

void install_local_monitor()
{
    if (monitor_installed.load(std::memory_order_acquire))
        return;

    // Do not create NSApplication or a run loop on behalf of an injected
    // Vulkan layer. A later probe retries after the host initializes AppKit.
    if (NSApp == nil || NSApp.isRunning == NO)
        return;

    const NSEventMask mask = NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged;
    local_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                          handler:^NSEvent *(NSEvent *event) {
        const NSEventModifierFlags flags = event.modifierFlags;
        if (event.type == NSEventTypeFlagsChanged) {
            const MangoHudKeySym key = keycode_to_keysym(event.keyCode);
            NSEventModifierFlags mask = 0;
            switch (key) {
            case XK_SHIFT_L: case XK_SHIFT_R: mask = NSEventModifierFlagShift; break;
            case XK_CONTROL_L: case XK_CONTROL_R: mask = NSEventModifierFlagControl; break;
            case XK_ALT_L: case XK_ALT_R: mask = NSEventModifierFlagOption; break;
            case XK_SUPER_L: case XK_SUPER_R: mask = NSEventModifierFlagCommand; break;
            case XK_CAPS_LOCK: mask = NSEventModifierFlagCapsLock; break;
            default: break;
            }
            if (mask)
                set_key(key, (flags & mask) != 0);
        } else if (event.type == NSEventTypeKeyDown || event.type == NSEventTypeKeyUp) {
            set_key(keycode_to_keysym(event.keyCode), event.type == NSEventTypeKeyDown);
        }

        return event;
    }];
    monitor_installed.store(local_monitor != nil, std::memory_order_release);
    if (monitor_installed.load(std::memory_order_acquire)) {
        [[NSNotificationCenter defaultCenter]
            addObserverForName:NSApplicationDidResignActiveNotification
                        object:NSApp
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(__unused NSNotification *notification) {
                        clear_pressed_keys();
                    }];
    }
}

void schedule_local_monitor_install()
{
    if (monitor_installed.load(std::memory_order_acquire) ||
        install_scheduled.exchange(true, std::memory_order_acq_rel))
        return;

    dispatch_async(dispatch_get_main_queue(), ^{
        install_local_monitor();
        install_scheduled.store(false, std::memory_order_release);
        if (!monitor_installed.load(std::memory_order_acquire)) {
            // The layer can be queried before Wine creates its AppKit app.
            // Retry at a low rate instead of permanently failing via call_once
            // or posting one main-queue block per rendered frame.
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC),
                           dispatch_get_main_queue(), ^{
                schedule_local_monitor_install();
            });
        }
    });
}

} // namespace

bool macos_keys_are_pressed(const std::vector<MangoHudKeySym>& keys) {
    if (keys.empty())
        return false;

    schedule_local_monitor_install();

    if (!monitor_installed.load(std::memory_order_acquire))
        return false;

    std::lock_guard<std::mutex> lock(state_mutex);
    for (const MangoHudKeySym key : keys) {
        if (pressed_keys.find(key) == pressed_keys.end())
            return false;
    }
    return true;
}
