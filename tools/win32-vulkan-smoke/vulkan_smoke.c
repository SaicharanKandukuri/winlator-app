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

static double counter_ms(LARGE_INTEGER frequency) {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart * 1000.0 / (double)frequency.QuadPart;
}

static int compare_doubles(const void *left, const void *right) {
    const double a = *(const double *)left;
    const double b = *(const double *)right;
    return (a > b) - (a < b);
}

static double percentile(double *values, uint32_t count, double quantile) {
    qsort(values, count, sizeof(*values), compare_doubles);
    uint32_t index = (uint32_t)((count - 1) * quantile + 0.5);
    return values[index];
}

static const char *probe_log_path =
    "C:\\users\\xuser\\Desktop\\udroid-vulkan-smoke.log";

static void probe_log(const char *stage) {
    FILE *log = fopen(probe_log_path, "a");
    if (!log) return;
    fprintf(log, "%s\n", stage);
    fclose(log);
}

static int has_extension(const VkExtensionProperties *extensions,
                         uint32_t extension_count, const char *name) {
    for (uint32_t i = 0; i < extension_count; i++) {
        if (strcmp(extensions[i].extensionName, name) == 0) return 1;
    }
    return 0;
}

static void probe_log_capabilities(
    const VkPhysicalDeviceProperties *properties,
    const VkPhysicalDeviceFeatures *features,
    const VkExtensionProperties *extensions,
    uint32_t extension_count) {
    FILE *log = fopen(probe_log_path, "a");
    if (!log) return;

    fprintf(log,
            "physical-device name=%s api=%u.%u.%u\n"
            "d3d-base geometryShader=%u robustBufferAccess=%u "
            "shaderStorageImageWriteWithoutFormat=%u\n"
            "d3d-9 depthClamp=%u depthBiasClamp=%u fillModeNonSolid=%u "
            "sampleRateShading=%u shaderClipDistance=%u "
            "shaderCullDistance=%u textureCompressionBC=%u\n"
            "d3d-10 fullDrawIndexUint32=%u shaderImageGatherExtended=%u "
            "dualSrcBlend=%u imageCubeArray=%u\n"
            "d3d-11_0 drawIndirectFirstInstance=%u "
            "fragmentStoresAndAtomics=%u multiDrawIndirect=%u "
            "tessellationShader=%u\n"
            "d3d-11_1 logicOp=%u variableMultisampleRate=%u "
            "vertexPipelineStoresAndAtomics=%u\n"
            "extensions shaderDrawParameters=%d hostQueryReset=%d "
            "transformFeedback=%d vertexAttributeDivisor=%d "
            "depthClipEnable=%d\n",
            properties->deviceName,
            VK_VERSION_MAJOR(properties->apiVersion),
            VK_VERSION_MINOR(properties->apiVersion),
            VK_VERSION_PATCH(properties->apiVersion),
            features->geometryShader,
            features->robustBufferAccess,
            features->shaderStorageImageWriteWithoutFormat,
            features->depthClamp,
            features->depthBiasClamp,
            features->fillModeNonSolid,
            features->sampleRateShading,
            features->shaderClipDistance,
            features->shaderCullDistance,
            features->textureCompressionBC,
            features->fullDrawIndexUint32,
            features->shaderImageGatherExtended,
            features->dualSrcBlend,
            features->imageCubeArray,
            features->drawIndirectFirstInstance,
            features->fragmentStoresAndAtomics,
            features->multiDrawIndirect,
            features->tessellationShader,
            features->logicOp,
            features->variableMultisampleRate,
            features->vertexPipelineStoresAndAtomics,
            has_extension(extensions, extension_count,
                          VK_KHR_SHADER_DRAW_PARAMETERS_EXTENSION_NAME),
            has_extension(extensions, extension_count,
                          VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME),
            has_extension(extensions, extension_count,
                          VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME),
            has_extension(extensions, extension_count,
                          VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME),
            has_extension(extensions, extension_count,
                          VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME));
    fclose(log);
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
    remove(probe_log_path);
    probe_log("start");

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
    LOAD_INSTANCE(vkGetPhysicalDeviceFeatures);
    LOAD_INSTANCE(vkEnumerateDeviceExtensionProperties);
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

    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(physical_device, &features);
    uint32_t extension_count = 0;
    if (vkEnumerateDeviceExtensionProperties(physical_device, NULL,
                                             &extension_count, NULL) != VK_SUCCESS)
        fail(window, "vkEnumerateDeviceExtensionProperties count failed");
    VkExtensionProperties *extensions =
        calloc(extension_count, sizeof(*extensions));
    if (!extensions) fail(window, "Out of memory");
    if (vkEnumerateDeviceExtensionProperties(physical_device, NULL,
                                             &extension_count,
                                             extensions) != VK_SUCCESS)
        fail(window, "vkEnumerateDeviceExtensionProperties failed");
    probe_log_capabilities(&properties, &features, extensions, extension_count);
    free(extensions);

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
    LOAD_DEVICE(vkCreateImageView);
    LOAD_DEVICE(vkDestroyImageView);
    LOAD_DEVICE(vkCreateRenderPass);
    LOAD_DEVICE(vkDestroyRenderPass);
    LOAD_DEVICE(vkCreateFramebuffer);
    LOAD_DEVICE(vkDestroyFramebuffer);
    LOAD_DEVICE(vkCreateCommandPool);
    LOAD_DEVICE(vkDestroyCommandPool);
    LOAD_DEVICE(vkAllocateCommandBuffers);
    LOAD_DEVICE(vkBeginCommandBuffer);
    LOAD_DEVICE(vkCmdBeginRenderPass);
    LOAD_DEVICE(vkCmdEndRenderPass);
    LOAD_DEVICE(vkEndCommandBuffer);
    LOAD_DEVICE(vkCreateSemaphore);
    LOAD_DEVICE(vkDestroySemaphore);
    LOAD_DEVICE(vkCreateFence);
    LOAD_DEVICE(vkDestroyFence);
    LOAD_DEVICE(vkWaitForFences);
    LOAD_DEVICE(vkResetFences);
    LOAD_DEVICE(vkQueueSubmit);
    LOAD_DEVICE(vkQueueWaitIdle);
    LOAD_DEVICE(vkDeviceWaitIdle);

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
    const char *format_name = format.format == VK_FORMAT_R8G8B8A8_UNORM
                                  ? "R8G8B8A8_UNORM"
                                  : "unexpected";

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
    probe_log("swapchain-created");

    uint32_t actual_image_count = 0;
    if (vkGetSwapchainImagesKHR(device, swapchain, &actual_image_count, NULL) != VK_SUCCESS ||
        actual_image_count < 2)
        fail(window, "Managed swapchain did not expose multiple images");

    VkImage *images = calloc(actual_image_count, sizeof(*images));
    VkImageView *image_views = calloc(actual_image_count, sizeof(*image_views));
    VkFramebuffer *framebuffers = calloc(actual_image_count, sizeof(*framebuffers));
    VkCommandBuffer *command_buffers = calloc(actual_image_count,
                                               sizeof(*command_buffers));
    if (!images || !image_views || !framebuffers || !command_buffers)
        fail(window, "Out of memory");
    if (vkGetSwapchainImagesKHR(device, swapchain, &actual_image_count, images) != VK_SUCCESS)
        fail(window, "vkGetSwapchainImagesKHR failed");
    probe_log("swapchain-images-fetched");

    for (uint32_t i = 0; i < actual_image_count; i++) {
        VkImageViewCreateInfo image_view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format.format,
            .components = {
                VK_COMPONENT_SWIZZLE_IDENTITY,
                VK_COMPONENT_SWIZZLE_IDENTITY,
                VK_COMPONENT_SWIZZLE_IDENTITY,
                VK_COMPONENT_SWIZZLE_IDENTITY,
            },
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        if (vkCreateImageView(device, &image_view_info, NULL, &image_views[i]) != VK_SUCCESS)
            fail(window, "vkCreateImageView failed");
    }
    probe_log("image-views-created");

    VkAttachmentDescription color_attachment = {
        .format = format.format,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
    };
    VkAttachmentReference color_reference = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_reference,
    };
    VkSubpassDependency dependency = {
        .srcSubpass = VK_SUBPASS_EXTERNAL,
        .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };
    VkRenderPassCreateInfo render_pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &color_attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = 1,
        .pDependencies = &dependency,
    };
    VkRenderPass render_pass = VK_NULL_HANDLE;
    if (vkCreateRenderPass(device, &render_pass_info, NULL, &render_pass) != VK_SUCCESS)
        fail(window, "vkCreateRenderPass failed");
    probe_log("render-pass-created");

    for (uint32_t i = 0; i < actual_image_count; i++) {
        VkFramebufferCreateInfo framebuffer_info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = render_pass,
            .attachmentCount = 1,
            .pAttachments = &image_views[i],
            .width = extent.width,
            .height = extent.height,
            .layers = 1,
        };
        if (vkCreateFramebuffer(device, &framebuffer_info, NULL, &framebuffers[i]) !=
            VK_SUCCESS)
            fail(window, "vkCreateFramebuffer failed");
    }
    probe_log("framebuffers-created");

    VkCommandPoolCreateInfo command_pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = queue_family,
    };
    VkCommandPool command_pool = VK_NULL_HANDLE;
    if (vkCreateCommandPool(device, &command_pool_info, NULL, &command_pool) != VK_SUCCESS)
        fail(window, "vkCreateCommandPool failed");
    probe_log("command-pool-created");
    VkCommandBufferAllocateInfo command_buffer_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = actual_image_count,
    };
    if (vkAllocateCommandBuffers(device, &command_buffer_info, command_buffers) != VK_SUCCESS)
        fail(window, "vkAllocateCommandBuffers failed");
    probe_log("command-buffers-allocated");

    const VkClearValue clear_colors[] = {
        { .color = { .float32 = { 0.03f, 0.34f, 0.42f, 1.0f } } },
        { .color = { .float32 = { 0.26f, 0.10f, 0.40f, 1.0f } } },
        { .color = { .float32 = { 0.10f, 0.38f, 0.22f, 1.0f } } },
    };
    for (uint32_t i = 0; i < actual_image_count; i++) {
        VkCommandBufferBeginInfo begin_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT,
        };
        if (vkBeginCommandBuffer(command_buffers[i], &begin_info) != VK_SUCCESS)
            fail(window, "vkBeginCommandBuffer failed");
        VkRenderPassBeginInfo render_begin_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = render_pass,
            .framebuffer = framebuffers[i],
            .renderArea = { .offset = { 0, 0 }, .extent = extent },
            .clearValueCount = 1,
            .pClearValues = &clear_colors[i % 3],
        };
        vkCmdBeginRenderPass(command_buffers[i], &render_begin_info,
                             VK_SUBPASS_CONTENTS_INLINE);
        vkCmdEndRenderPass(command_buffers[i]);
        if (vkEndCommandBuffer(command_buffers[i]) != VK_SUCCESS)
            fail(window, "vkEndCommandBuffer failed");
    }
    probe_log("command-buffers-recorded");

    char title[512];
    snprintf(title, sizeof(title), "uDroid Vulkan: %s - %u images",
             properties.deviceName, actual_image_count);
    SetWindowTextA(window, title);

    enum { FRAME_COUNT = 360, FRAME_SLOTS = 2 };
    VkSemaphoreCreateInfo semaphore_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    VkFenceCreateInfo fence_info = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    VkSemaphore image_available[FRAME_SLOTS] = { VK_NULL_HANDLE };
    VkSemaphore render_finished[FRAME_SLOTS] = { VK_NULL_HANDLE };
    VkFence frame_fences[FRAME_SLOTS] = { VK_NULL_HANDLE };
    for (uint32_t i = 0; i < FRAME_SLOTS; i++) {
        if (vkCreateSemaphore(device, &semaphore_info, NULL, &image_available[i]) !=
                VK_SUCCESS ||
            vkCreateSemaphore(device, &semaphore_info, NULL, &render_finished[i]) !=
                VK_SUCCESS ||
            vkCreateFence(device, &fence_info, NULL, &frame_fences[i]) != VK_SUCCESS)
            fail(window, "Frame synchronization creation failed");
    }
    probe_log("frame-synchronization-created");

    LARGE_INTEGER counter_frequency;
    QueryPerformanceFrequency(&counter_frequency);
    double acquire_times[FRAME_COUNT];
    double submit_times[FRAME_COUNT];
    double present_times[FRAME_COUNT];
    double benchmark_start = counter_ms(counter_frequency);
    uint64_t seen_image_indices = 0;
    for (uint32_t frame = 0; frame < FRAME_COUNT; frame++) {
        MSG message;
        while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) frame = FRAME_COUNT;
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
        if (frame >= FRAME_COUNT) break;

        uint32_t slot = frame % FRAME_SLOTS;
        if (vkWaitForFences(device, 1, &frame_fences[slot], VK_TRUE, UINT64_MAX) !=
                VK_SUCCESS ||
            vkResetFences(device, 1, &frame_fences[slot]) != VK_SUCCESS)
            fail(window, "Frame fence wait/reset failed");
        if (frame < 3) probe_log("frame-fence-ready");

        uint32_t image_index = 0;
        double acquire_start = counter_ms(counter_frequency);
        VkResult acquire_result = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX,
                                                        image_available[slot],
                                                        VK_NULL_HANDLE, &image_index);
        acquire_times[frame] = counter_ms(counter_frequency) - acquire_start;
        if (acquire_result != VK_SUCCESS && acquire_result != VK_SUBOPTIMAL_KHR)
            fail(window, "vkAcquireNextImageKHR failed");
        if (frame < 3) probe_log("frame-image-acquired");
        if (image_index < 64) seen_image_indices |= UINT64_C(1) << image_index;

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit_info = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &image_available[slot],
            .pWaitDstStageMask = &wait_stage,
            .commandBufferCount = 1,
            .pCommandBuffers = &command_buffers[image_index],
            .signalSemaphoreCount = 1,
            .pSignalSemaphores = &render_finished[slot],
        };
        double submit_start = counter_ms(counter_frequency);
        if (vkQueueSubmit(queue, 1, &submit_info, frame_fences[slot]) != VK_SUCCESS)
            fail(window, "vkQueueSubmit failed");
        if (frame < 3) probe_log("frame-submitted");
        submit_times[frame] = counter_ms(counter_frequency) - submit_start;

        VkPresentInfoKHR present_info = {
            .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &render_finished[slot],
            .swapchainCount = 1,
            .pSwapchains = &swapchain,
            .pImageIndices = &image_index,
        };
        double present_start = counter_ms(counter_frequency);
        VkResult present_result = vkQueuePresentKHR(queue, &present_info);
        present_times[frame] = counter_ms(counter_frequency) - present_start;
        if (present_result != VK_SUCCESS && present_result != VK_SUBOPTIMAL_KHR)
            fail(window, "vkQueuePresentKHR failed");
        if (frame < 3) probe_log("frame-presented");

        snprintf(title, sizeof(title), "uDroid Vulkan: %s - image %u - frame %u/%u",
                 properties.deviceName, image_index, frame + 1, FRAME_COUNT);
        SetWindowTextA(window, title);
    }

    if (vkDeviceWaitIdle(device) != VK_SUCCESS)
        fail(window, "vkDeviceWaitIdle failed");
    double elapsed_ms = counter_ms(counter_frequency) - benchmark_start;

    if ((seen_image_indices & (seen_image_indices - 1)) == 0)
        fail(window, "Swapchain acquisition did not rotate between images");

    char results[1024];
    snprintf(results, sizeof(results),
             "%u rendered Vulkan frames completed.\n\n"
             "Rate: %.1f frames/s\n"
             "Acquire: p50 %.3f ms, p95 %.3f ms\n"
             "Submit: p50 %.3f ms, p95 %.3f ms\n"
             "Present: p50 %.3f ms, p95 %.3f ms\n"
             "Swapchain images: %u\n"
             "Surface format: %s\nGPU: %s",
             FRAME_COUNT, FRAME_COUNT * 1000.0 / elapsed_ms,
             percentile(acquire_times, FRAME_COUNT, 0.50),
             percentile(acquire_times, FRAME_COUNT, 0.95),
             percentile(submit_times, FRAME_COUNT, 0.50),
             percentile(submit_times, FRAME_COUNT, 0.95),
             percentile(present_times, FRAME_COUNT, 0.50),
             percentile(present_times, FRAME_COUNT, 0.95),
             actual_image_count, format_name, properties.deviceName);
    MessageBoxA(window, results, "uDroid Vulkan render benchmark passed",
                MB_OK | MB_ICONINFORMATION);

    for (uint32_t i = 0; i < FRAME_SLOTS; i++) {
        vkDestroyFence(device, frame_fences[i], NULL);
        vkDestroySemaphore(device, render_finished[i], NULL);
        vkDestroySemaphore(device, image_available[i], NULL);
    }
    vkDestroyCommandPool(device, command_pool, NULL);
    for (uint32_t i = 0; i < actual_image_count; i++) {
        vkDestroyFramebuffer(device, framebuffers[i], NULL);
        vkDestroyImageView(device, image_views[i], NULL);
    }
    vkDestroyRenderPass(device, render_pass, NULL);
    free(command_buffers);
    free(framebuffers);
    free(image_views);
    free(images);
    vkDestroySwapchainKHR(device, swapchain, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, surface, NULL);
    vkDestroyInstance(instance, NULL);
    FreeLibrary(loader);
    return 0;
}
