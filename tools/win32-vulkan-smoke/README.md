# Win32 Vulkan swapchain smoke test

This probe verifies that a Winlator container can create a Win32 Vulkan surface,
rotate through multiple swapchain images, render visible clear passes, and present
360 frames with two frames in flight. It reports acquire, submit, and present p50
and p95 timings so the guest ICD and Android WSI path can be measured separately.
The text log also records the core features and device extensions required by
DXVK's D3D feature-level negotiation, allowing a direct Vulkan success to be
distinguished from D3D10/11 capability coverage.

Build an x86-64 Windows executable with Zig:

```sh
mkdir -p tools/win32-vulkan-smoke/build
zig cc -target x86_64-windows-gnu -O2 \
  -Iapp/src/main/cpp/vortekrenderer/include \
  tools/win32-vulkan-smoke/vulkan_smoke.c \
  -luser32 -lgdi32 \
  -o tools/win32-vulkan-smoke/build/udroid-vulkan-smoke.exe
```

Copy the executable into a container and launch it with the experimental
`uDroid Vendor` Vulkan backend. Success requires at least two distinct acquired
image indices, visible alternating colors, and finishes with a benchmark dialog.
