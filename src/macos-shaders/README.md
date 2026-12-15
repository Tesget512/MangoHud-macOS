# macOS overlay shader headers

These headers embed SPIR-V compiled from `../overlay.vert` and
`../overlay.frag`, with `../mangohud-next/client/colors.glsl` as the fragment
shader include. They let Intel macOS builds avoid requiring a host-installed
`glslangValidator`, which has no Homebrew bottle for this machine class.

When any listed shader source changes, regenerate both headers with a trusted
`glslangValidator` using the same command as `src/meson.build`:

```sh
glslangValidator -V -x -o src/macos-shaders/overlay.frag.spv.h src/overlay.frag
glslangValidator -V -x -o src/macos-shaders/overlay.vert.spv.h src/overlay.vert
```

The generated headers contain comma-separated `uint32_t` words and are included
inside array initializers in `vulkan.cpp`.
