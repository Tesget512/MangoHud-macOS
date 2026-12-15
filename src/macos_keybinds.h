#pragma once

#include <vector>

using MangoHudKeySym = unsigned long;

// Reads only key events delivered to this process's focused AppKit window.
// Returns false until the local event monitor is installed by the main queue.
bool macos_keys_are_pressed(const std::vector<MangoHudKeySym>& keys);
