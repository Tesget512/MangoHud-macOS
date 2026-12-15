# MangoHud for macOS

This project is an x86_64 macOS, pure Vulkan Explicit Layer port based on
[flightlessmango/MangoHud](https://github.com/flightlessmango/MangoHud), an MIT
licensed upstream project. The `master` branch tracks the upstream baseline;
macOS-specific changes are maintained on the `macos` branch.

The layer has no Metal linkage. It is intended for Vulkan applications using
AccelVK (including Wine games) and native macOS Vulkan applications, including
applications using MoltenVK. MoltenVK is an application-side Vulkan
implementation; MangoHud itself does not link to it.

## Install and launch

Extract the release archive. Its `explicit_layer.d` directory contains
`libMangoHud.dylib` and `MangoHud.x86_64.json`. Add that directory to the
Vulkan loader's layer search path while preserving any paths already set, and
enable MangoHud for the target process:

```sh
export VK_ADD_LAYER_PATH="/path/to/explicit_layer.d${VK_ADD_LAYER_PATH:+:$VK_ADD_LAYER_PATH}"
export MANGOHUD=1
export MANGOHUD_CONFIG="horizontal=1,position=top-left,fps=1,frametime=1,gpu_stats=1"
exec /path/to/vulkan-application
```

For a detailed monitoring card, use:

```sh
export VK_ADD_LAYER_PATH="/path/to/explicit_layer.d${VK_ADD_LAYER_PATH:+:$VK_ADD_LAYER_PATH}"
export MANGOHUD=1
export MANGOHUD_CONFIG="legacy_layout=0,horizontal=0,position=top-left,fps=1,frametime=1,gpu_stats=1,gpu_temp=1,gpu_core_clock=1,gpu_power=1,vram=1,gpu_mem_clock=1,cpu_stats=1,ram=1,frame_timing=1"
exec /path/to/vulkan-application
```

These variables must be present in the Vulkan application's environment. A
launcher can set them per game; for Wine, configure them in the environment
used to start the Windows application. MangoHud retains its upstream
configuration parser, so `MANGOHUD_CONFIGFILE`, `MangoHud.conf`, presets, and
other supported options remain available. See the [upstream configuration
guide](https://github.com/flightlessmango/MangoHud#hud-configuration) for the
full option reference.

Vulmet includes this layer as a managed component and exposes HUD backend and
preset settings in its UI and CLI:
[Vulmet](https://github.com/Tesget512/Vulmet).

## Reproducible build

On an Intel x86_64 Mac with Apple Command Line Tools, Meson, Ninja, and Python
available, build and package the portable layer with:

```sh
scripts/build-macos.sh
scripts/package-macos.sh
```

The package is written to `dist/MangoHud-macos-layer/`. The packaging script
checks `otool -L` for Metal/MoltenVK and Homebrew absolute-path dependencies,
then verifies that the layer loads with `RTLD_NOW`. The release artifact
contains the manifest, dylib, license, and this document.

## Hardware telemetry and platform boundaries

Frame timing and FPS come from Vulkan presentation. CPU and memory statistics
use macOS Mach and process APIs. GPU load, VRAM, clocks, temperature, and power
are collected from `IOAccelerator` performance statistics when the active
device exposes them. GPU telemetry is matched against the active Vulkan
physical device; unsupported or unavailable metrics are hidden. Reported
metrics therefore vary by GPU and driver. This is an x86_64 macOS build; it
does not add OpenGL, GLX, Wayland, or Linux telemetry backends.

Runtime keybinds are process-local and depend on the application's event
loop/window focus. They do not install a global keyboard hook or request
Accessibility/Input Monitoring permissions.
