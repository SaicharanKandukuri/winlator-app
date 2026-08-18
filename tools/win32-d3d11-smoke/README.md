# Win32 D3D11/DXVK smoke

This probe compiles a small HLSL vertex/pixel pipeline, draws a colored
triangle, and presents 360 animated Direct3D 11 frames through the container's
DXVK installation. It is the first gate above the raw Vulkan WSI probe: success
proves DXGI swapchain creation, shader and pipeline handling, D3D11 rendering,
DXVK translation, and the Android vendor Vulkan presentation path.

Before rendering, it records three independent device-creation results in
`C:\\users\\xuser\\Desktop\\udroid-d3d11-smoke.log`: an 11_1-only request, an
11_1 request with 11_0/10_0 fallbacks, and an 11_0-only request. This separates
an unsupported D3D 11.1 capability from broken feature-level fallback.

Build from the repository root with Zig:

```sh
mkdir -p tools/win32-d3d11-smoke/build
zig cc -target x86_64-windows-gnu -O2 \
  tools/win32-d3d11-smoke/d3d11_smoke.c \
  -ld3d11 -ldxgi -luuid -luser32 -lgdi32 \
  -o tools/win32-d3d11-smoke/build/udroid-d3d11-smoke.exe
```
