# Win32 Vulkan swapchain smoke test

This probe verifies that a Winlator container can create a Win32 Vulkan surface,
rotate through multiple swapchain images, and complete 180 acquire/present cycles.
It renders no scene; its purpose is to isolate the guest ICD and Android WSI path.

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
image indices and finishes with a pass dialog.
