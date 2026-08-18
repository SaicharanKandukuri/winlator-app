#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vulkan/vulkan_core.h>

#define VK_KHR_WIN32_SURFACE_EXTENSION_NAME "VK_KHR_win32_surface"

typedef VkFlags VkWin32SurfaceCreateFlagsKHR;
typedef struct VkWin32SurfaceCreateInfoKHR {
    VkStructureType sType;
    const void *pNext;
    VkWin32SurfaceCreateFlagsKHR flags;
    HINSTANCE hinstance;
    HWND hwnd;
} VkWin32SurfaceCreateInfoKHR;

typedef VkResult (VKAPI_PTR *PFN_vkCreateWin32SurfaceKHR)(
    VkInstance instance,
    const VkWin32SurfaceCreateInfoKHR *create_info,
    const VkAllocationCallbacks *allocator,
    VkSurfaceKHR *surface);

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam,
                                    LPARAM lparam) {
    if (message == WM_CLOSE || message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window, message, wparam, lparam);
}

static void fail(HWND window, const char *message) {
    MessageBoxA(window, message, "uDroid Vulkan smoke failed", MB_OK | MB_ICONERROR);
    ExitProcess(1);
}

#define LOAD_GLOBAL(name)                                                          \
    PFN_##name name = (PFN_##name)get_instance_proc_addr(VK_NULL_HANDLE, #name);  \
    if (!(name)) fail(window, "Missing Vulkan entry point: " #name)

#define LOAD_INSTANCE(name)                                                   \
    PFN_##name name = (PFN_##name)get_instance_proc_addr(instance, #name);   \
    if (!(name)) fail(window, "Missing Vulkan entry point: " #name)

#define LOAD_DEVICE(name)                                                   \
    PFN_##name name = (PFN_##name)get_device_proc_addr(device, #name);     \
    if (!(name)) fail(window, "Missing Vulkan entry point: " #name)

int WINAPI WinMain(HINSTANCE application, HINSTANCE previous, LPSTR command_line,
                   int show_command) {
    (void)previous;
    (void)command_line;

    const char *class_name = "uDroidVulkanSmoke";
    WNDCLASSA window_class = {
        .style = CS_HREDRAW | CS_VREDRAW,
        .lpfnWndProc = window_proc,
        .hInstance = application,
        .hCursor = LoadCursorA(NULL, IDC_ARROW),
        .lpszClassName = class_name,
    };
    if (!RegisterClassA(&window_class)) return 1;

    HWND window = CreateWindowExA(0, class_name, "uDroid Vulkan swapchain smoke",
                                  WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 800, 480,
                                  NULL, NULL, application, NULL);
    if (!window) return 1;

    HMODULE loader = LoadLibraryA("vulkan-1.dll");
    if (!loader) fail(window, "vulkan-1.dll was not found");
    PFN_vkGetInstanceProcAddr get_instance_proc_addr =
        (PFN_vkGetInstanceProcAddr)GetProcAddress(loader, "vkGetInstanceProcAddr");
    if (!get_instance_proc_addr) fail(window, "vkGetInstanceProcAddr was not found");

    LOAD_GLOBAL(vkCreateInstance);
    const char *instance_extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
    };
    VkApplicationInfo application_info = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "uDroid Vulkan swapchain smoke",
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .pEngineName = "none",
        .engineVersion = VK_MAKE_VERSION(1, 0, 0),
        .apiVersion = VK_API_VERSION_1_0,
    };
    VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &application_info,
        .enabledExtensionCount = 2,
        .ppEnabledExtensionNames = instance_extensions,
    };
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&instance_info, NULL, &instance) != VK_SUCCESS)
        fail(window, "vkCreateInstance failed");

    LOAD_INSTANCE(vkDestroyInstance);
    LOAD_INSTANCE(vkCreateWin32SurfaceKHR);
    LOAD_INSTANCE(vkDestroySurfaceKHR);
    LOAD_INSTANCE(vkEnumeratePhysicalDevices);
    LOAD_INSTANCE(vkGetPhysicalDeviceProperties);
    LOAD_INSTANCE(vkGetPhysicalDeviceQueueFamilyProperties);
    LOAD_INSTANCE(vkGetPhysicalDeviceSurfaceSupportKHR);
    LOAD_INSTANCE(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    LOAD_INSTANCE(vkGetPhysicalDeviceSurfaceFormatsKHR);
    LOAD_INSTANCE(vkCreateDevice);
    LOAD_INSTANCE(vkGetDeviceProcAddr);

    VkWin32SurfaceCreateInfoKHR surface_info = {
        .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
        .hinstance = application,
        .hwnd = window,
    };
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (vkCreateWin32SurfaceKHR(instance, &surface_info, NULL, &surface) != VK_SUCCESS)
        fail(window, "vkCreateWin32SurfaceKHR failed");

    uint32_t physical_device_count = 0;
    if (vkEnumeratePhysicalDevices(instance, &physical_device_count, NULL) != VK_SUCCESS ||
        physical_device_count == 0)
        fail(window, "No Vulkan physical device found");
    VkPhysicalDevice *physical_devices = calloc(physical_device_count,
                                                 sizeof(*physical_devices));
    if (!physical_devices) fail(window, "Out of memory");
    if (vkEnumeratePhysicalDevices(instance, &physical_device_count, physical_devices) !=
        VK_SUCCESS)
        fail(window, "vkEnumeratePhysicalDevices failed");
    VkPhysicalDevice physical_device = physical_devices[0];
    free(physical_devices);

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical_device, &properties);

    uint32_t queue_family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count, NULL);
    VkQueueFamilyProperties *queue_families = calloc(queue_family_count,
                                                      sizeof(*queue_families));
    if (!queue_families) fail(window, "Out of memory");
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &queue_family_count,
                                             queue_families);
    uint32_t queue_family = UINT32_MAX;
    for (uint32_t i = 0; i < queue_family_count; i++) {
        VkBool32 surface_supported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(physical_device, i, surface,
                                             &surface_supported);
        if ((queue_families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && surface_supported) {
            queue_family = i;
            break;
        }
    }
    free(queue_families);
    if (queue_family == UINT32_MAX) fail(window, "No graphics/present queue found");

    float queue_priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = queue_family,
        .queueCount = 1,
        .pQueuePriorities = &queue_priority,
    };
    const char *device_extensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo device_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = device_extensions,
    };
    VkDevice device = VK_NULL_HANDLE;
    if (vkCreateDevice(physical_device, &device_info, NULL, &device) != VK_SUCCESS)
        fail(window, "vkCreateDevice failed");

    PFN_vkGetDeviceProcAddr get_device_proc_addr = vkGetDeviceProcAddr;
    LOAD_DEVICE(vkDestroyDevice);
    LOAD_DEVICE(vkGetDeviceQueue);
    LOAD_DEVICE(vkCreateSwapchainKHR);
    LOAD_DEVICE(vkDestroySwapchainKHR);
    LOAD_DEVICE(vkGetSwapchainImagesKHR);
    LOAD_DEVICE(vkAcquireNextImageKHR);
    LOAD_DEVICE(vkQueuePresentKHR);
    LOAD_DEVICE(vkCreateSemaphore);
    LOAD_DEVICE(vkDestroySemaphore);
    LOAD_DEVICE(vkQueueWaitIdle);

    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, queue_family, 0, &queue);

    VkSurfaceCapabilitiesKHR capabilities;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device, surface,
                                                  &capabilities) != VK_SUCCESS)
        fail(window, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed");
    uint32_t format_count = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count,
                                             NULL) != VK_SUCCESS || format_count == 0)
        fail(window, "No surface format found");
    VkSurfaceFormatKHR *formats = calloc(format_count, sizeof(*formats));
    if (!formats) fail(window, "Out of memory");
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, formats);
    VkSurfaceFormatKHR format = formats[0];
    free(formats);

    uint32_t image_count = capabilities.minImageCount;
    if (capabilities.maxImageCount && image_count > capabilities.maxImageCount)
        image_count = capabilities.maxImageCount;
    VkExtent2D extent = capabilities.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = 800;
        extent.height = 480;
    }
    VkCompositeAlphaFlagBitsKHR composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(capabilities.supportedCompositeAlpha & composite_alpha)) {
        const VkCompositeAlphaFlagBitsKHR candidates[] = {
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        };
        for (uint32_t i = 0; i < 3; i++) {
            if (capabilities.supportedCompositeAlpha & candidates[i]) {
                composite_alpha = candidates[i];
                break;
            }
        }
    }
    VkSwapchainCreateInfoKHR swapchain_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface,
        .minImageCount = image_count,
        .imageFormat = format.format,
        .imageColorSpace = format.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = capabilities.currentTransform,
        .compositeAlpha = composite_alpha,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
    };
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(device, &swapchain_info, NULL, &swapchain) != VK_SUCCESS)
        fail(window, "vkCreateSwapchainKHR failed");

    uint32_t actual_image_count = 0;
    if (vkGetSwapchainImagesKHR(device, swapchain, &actual_image_count, NULL) != VK_SUCCESS ||
        actual_image_count < 2)
        fail(window, "Managed swapchain did not expose multiple images");

    char title[512];
    snprintf(title, sizeof(title), "uDroid Vulkan: %s - %u images",
             properties.deviceName, actual_image_count);
    SetWindowTextA(window, title);

    VkSemaphoreCreateInfo semaphore_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    uint64_t seen_image_indices = 0;
    for (uint32_t frame = 0; frame < 180; frame++) {
        MSG message;
        while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) frame = 180;
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
        if (frame >= 180) break;

        VkSemaphore acquired = VK_NULL_HANDLE;
        if (vkCreateSemaphore(device, &semaphore_info, NULL, &acquired) != VK_SUCCESS)
            fail(window, "vkCreateSemaphore failed");
        uint32_t image_index = 0;
        VkResult acquire_result = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX,
                                                        acquired, VK_NULL_HANDLE,
                                                        &image_index);
        if (acquire_result != VK_SUCCESS && acquire_result != VK_SUBOPTIMAL_KHR)
            fail(window, "vkAcquireNextImageKHR failed");
        if (image_index < 64) seen_image_indices |= UINT64_C(1) << image_index;
        VkPresentInfoKHR present_info = {
            .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &acquired,
            .swapchainCount = 1,
            .pSwapchains = &swapchain,
            .pImageIndices = &image_index,
        };
        VkResult present_result = vkQueuePresentKHR(queue, &present_info);
        if (present_result != VK_SUCCESS && present_result != VK_SUBOPTIMAL_KHR)
            fail(window, "vkQueuePresentKHR failed");
        vkQueueWaitIdle(queue);
        vkDestroySemaphore(device, acquired, NULL);

        snprintf(title, sizeof(title), "uDroid Vulkan: %s - image %u - frame %u/180",
                 properties.deviceName, image_index, frame + 1);
        SetWindowTextA(window, title);
        Sleep(16);
    }

    if ((seen_image_indices & (seen_image_indices - 1)) == 0)
        fail(window, "Swapchain acquisition did not rotate between images");

    MessageBoxA(window, "180 Vulkan acquire/present cycles completed.",
                "uDroid Vulkan smoke passed", MB_OK | MB_ICONINFORMATION);
    vkQueueWaitIdle(queue);
    vkDestroySwapchainKHR(device, swapchain, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, surface, NULL);
    vkDestroyInstance(instance, NULL);
    FreeLibrary(loader);
    return 0;
}
