#include "xwindow_swapchain.h"
#include "vulkan_helper.h"

#include <unistd.h>

void getWindowExtent(JMethods* jmethods, int windowId, VkExtent2D* extent) {
    extent->width = (*jmethods->env)->CallIntMethod(jmethods->env, jmethods->obj, jmethods->getWindowWidth, windowId);
    extent->height = (*jmethods->env)->CallIntMethod(jmethods->env, jmethods->obj, jmethods->getWindowHeight, windowId);
}

static AHardwareBuffer* getWindowHardwareBuffer(JMethods* jmethods, int windowId, jboolean useHALPixelFormatBGRA8888) {
    jlong hardwareBufferPtr = (*jmethods->env)->CallLongMethod(jmethods->env, jmethods->obj, jmethods->getWindowHardwareBuffer, windowId, useHALPixelFormatBGRA8888);
    return (AHardwareBuffer*)hardwareBufferPtr;
}

static AHardwareBuffer* createWindowHardwareBuffer(JMethods* jmethods, int windowId, jboolean useHALPixelFormatBGRA8888) {
    jlong hardwareBufferPtr = (*jmethods->env)->CallLongMethod(jmethods->env, jmethods->obj, jmethods->createWindowHardwareBuffer, windowId, useHALPixelFormatBGRA8888);
    return (AHardwareBuffer*)hardwareBufferPtr;
}

static void destroyWindowHardwareBuffer(JMethods* jmethods, AHardwareBuffer* hardwareBuffer) {
    (*jmethods->env)->CallVoidMethod(jmethods->env, jmethods->obj, jmethods->destroyWindowHardwareBuffer, (jlong)hardwareBuffer);
}

static VkResult createImageMemory(VkDevice device, VkImage image, AHardwareBuffer* hardwareBuffer, VkDeviceMemory* pMemory) {
    VkAndroidHardwareBufferPropertiesANDROID ahbProperties = {0};
    ahbProperties.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
    VkResult result = vulkanWrapper.vkGetAndroidHardwareBufferPropertiesANDROID(device, hardwareBuffer, &ahbProperties);
    if (result != VK_SUCCESS) return result;

    VkImportAndroidHardwareBufferInfoANDROID memoryImportInfo = {0};
    memoryImportInfo.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
    memoryImportInfo.buffer = hardwareBuffer;

    VkMemoryDedicatedAllocateInfo memoryDedicatedInfo = {0};
    memoryDedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    memoryDedicatedInfo.pNext = &memoryImportInfo;
    memoryDedicatedInfo.image = image;
    memoryDedicatedInfo.buffer = VK_NULL_HANDLE;

    VkMemoryAllocateInfo memoryInfo = {0};
    memoryInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memoryInfo.pNext = &memoryDedicatedInfo;
    memoryInfo.allocationSize = ahbProperties.allocationSize;
    memoryInfo.memoryTypeIndex = getMemoryTypeIndex(ahbProperties.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkDeviceMemory memory;
    result = vulkanWrapper.vkAllocateMemory(device, &memoryInfo, NULL, &memory);
    if (result != VK_SUCCESS) return result;

    result = vulkanWrapper.vkBindImageMemory(device, image, memory, 0);
    if (result != VK_SUCCESS) {
        vulkanWrapper.vkFreeMemory(device, memory, NULL);
        return result;
    }

    *pMemory = memory;
    return VK_SUCCESS;
}

static VkResult createImage(VkDevice device, XWindowSwapchain* swapchain, XWindowSwapchain_Image* swapchainImage) {
    jboolean useHALPixelFormatBGRA8888 = swapchain->imageFormat == VK_FORMAT_B8G8R8A8_UNORM || swapchain->imageFormat == VK_FORMAT_B8G8R8A8_SRGB;
    AHardwareBuffer* hardwareBuffer = swapchain->managedBuffers
        ? createWindowHardwareBuffer(swapchain->jmethods, swapchain->windowId, useHALPixelFormatBGRA8888)
        : getWindowHardwareBuffer(swapchain->jmethods, swapchain->windowId, useHALPixelFormatBGRA8888);
    if (!hardwareBuffer) return VK_ERROR_OUT_OF_DEVICE_MEMORY;

    AHardwareBuffer_Desc ahbDesc = {0};
    AHardwareBuffer_describe(hardwareBuffer, &ahbDesc);

    VkExternalFormatANDROID externalFormatAndroid = {0};
    externalFormatAndroid.sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID;
    externalFormatAndroid.externalFormat = 0;

    VkExternalMemoryImageCreateInfo externalMemoryImageInfo = {0};
    externalMemoryImageInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    externalMemoryImageInfo.pNext = &externalFormatAndroid;
    externalMemoryImageInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

    VkImageCreateInfo imageInfo = {0};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.pNext = &externalMemoryImageInfo;
    imageInfo.flags = VK_IMAGE_CREATE_ALIAS_BIT;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = swapchain->imageFormat;
    imageInfo.extent.width = ahbDesc.width;
    imageInfo.extent.height = ahbDesc.height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = swapchain->imageUsage;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage image;
    VkDeviceMemory memory;
    VkResult result;

    result = vulkanWrapper.vkCreateImage(device, &imageInfo, NULL, &image);
    if (result != VK_SUCCESS) goto error;

    result = createImageMemory(device, image, hardwareBuffer, &memory);
    if (result != VK_SUCCESS) {
        vulkanWrapper.vkDestroyImage(device, image, NULL);
        goto error;
    }

    swapchainImage->image = image;
    swapchainImage->memory = memory;
    swapchainImage->hardwareBuffer = hardwareBuffer;
    return VK_SUCCESS;

error:
    if (swapchain->managedBuffers) destroyWindowHardwareBuffer(swapchain->jmethods, hardwareBuffer);
    return result;
}

int getSurfaceMinImageCount() {
    return 1;
}

VkSurfaceFormatKHR* getSurfaceFormats(uint32_t* formatCount) {
    static const VkFormat supportedFormats[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
    int supportedFormatCount = ARRAY_SIZE(supportedFormats);
    VkSurfaceFormatKHR* surfaceFormats = calloc(supportedFormatCount, sizeof(VkSurfaceFormatKHR));

    if (formatCount) *formatCount = supportedFormatCount;

    for (int i = 0; i < supportedFormatCount; i++) {
        surfaceFormats[i].format = supportedFormats[i];
        surfaceFormats[i].colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    }

    return surfaceFormats;
}

XWindowSwapchain* XWindowSwapchain_create(VkDevice device, uint32_t graphicsQueueIndex, VkSwapchainCreateInfoKHR* swapchainInfo, JMethods* jmethods, int windowId, bool managedBuffers) {
    XWindowSwapchain* swapchain = calloc(1, sizeof(XWindowSwapchain));
    swapchain->windowId = windowId;
    swapchain->imageCount = managedBuffers && swapchainInfo->minImageCount < 2
        ? 2
        : swapchainInfo->minImageCount;
    if (swapchain->imageCount == 0) {
        free(swapchain);
        return NULL;
    }
    swapchain->images = calloc(swapchain->imageCount, sizeof(XWindowSwapchain_Image));
    swapchain->imageFormat = swapchainInfo->imageFormat;
    swapchain->imageUsage = swapchainInfo->imageUsage;
    swapchain->device = device;
    memcpy(&swapchain->imageExtent, &swapchainInfo->imageExtent, sizeof(VkExtent2D));
    swapchain->jmethods = jmethods;
    swapchain->managedBuffers = managedBuffers;

    VkResult result;
    for (int i = 0; i < swapchain->imageCount; i++) {
        result = createImage(device, swapchain, &swapchain->images[i]);
        if (result != VK_SUCCESS) goto error;
    }

    vulkanWrapper.vkGetDeviceQueue(device, graphicsQueueIndex, 0, &swapchain->queue);
    if (managedBuffers) {
        __android_log_print(ANDROID_LOG_INFO, "uDroidVortekWSI",
                            "managed swapchain created: window=%d images=%d extent=%ux%u",
                            windowId, swapchain->imageCount,
                            swapchain->imageExtent.width, swapchain->imageExtent.height);
    }
    return swapchain;

error:
    for (int i = 0; i < swapchain->imageCount; i++) {
        XWindowSwapchain_Image* image = &swapchain->images[i];
        if (image->image) vulkanWrapper.vkDestroyImage(device, image->image, NULL);
        if (image->memory) vulkanWrapper.vkFreeMemory(device, image->memory, NULL);
        if (managedBuffers && image->hardwareBuffer) destroyWindowHardwareBuffer(jmethods, image->hardwareBuffer);
    }
    MEMFREE(swapchain->images);
    MEMFREE(swapchain);
    return NULL;
}

void XWindowSwapchain_destroy(VkDevice device, XWindowSwapchain* swapchain) {
    if (!swapchain) return;
    for (int i = 0; i < swapchain->imageCount; i++) {
        vulkanWrapper.vkDestroyImage(device, swapchain->images[i].image, NULL);
        vulkanWrapper.vkFreeMemory(device, swapchain->images[i].memory, NULL);
        if (swapchain->managedBuffers) destroyWindowHardwareBuffer(swapchain->jmethods, swapchain->images[i].hardwareBuffer);
    }

    MEMFREE(swapchain->images);
    MEMFREE(swapchain);
}

VkResult XWindowSwapchain_acquireNextImage(XWindowSwapchain* swapchain, uint64_t timeout, VkSemaphore signalSemaphore, VkFence fence, uint32_t* imageIndex) {
    if (signalSemaphore || fence) {
        VkSubmitInfo submitInfo = {0};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        if (signalSemaphore) {
            submitInfo.pSignalSemaphores = &signalSemaphore;
            submitInfo.signalSemaphoreCount = 1;
        }

        VkResult result = vulkanWrapper.vkQueueSubmit(swapchain->queue, 1, &submitInfo, fence);
        if (result == VK_ERROR_DEVICE_LOST) return result;
    }

    VkExtent2D windowSize;
    getWindowExtent(swapchain->jmethods, swapchain->windowId, &windowSize);

    VkResult result = VK_SUCCESS;
    if (swapchain->imageExtent.width != windowSize.width || swapchain->imageExtent.height != windowSize.height) {
        result = VK_ERROR_SURFACE_LOST_KHR;
    }

    *imageIndex = swapchain->managedBuffers ? swapchain->nextImageIndex : 0;
    if (swapchain->managedBuffers) swapchain->nextImageIndex = (swapchain->nextImageIndex + 1) % swapchain->imageCount;
    return result;
}

int XWindowSwapchain_preparePresent(XWindowSwapchain* swapchain, uint32_t waitSemaphoreCount, const VkSemaphore* waitSemaphores) {
    if (!swapchain->managedBuffers) return -1;

    bool canExportFence = vulkanWrapper.vkGetFenceFd != NULL;
    VkExportFenceCreateInfo exportInfo = {0};
    exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO;
    exportInfo.handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;

    VkFenceCreateInfo fenceInfo = {0};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.pNext = canExportFence ? &exportInfo : NULL;

    VkFence fence = VK_NULL_HANDLE;
    VkResult result = vulkanWrapper.vkCreateFence(swapchain->device, &fenceInfo, NULL, &fence);
    if (result != VK_SUCCESS) return -2;

    VkPipelineStageFlags* waitStages = NULL;
    if (waitSemaphoreCount > 0) {
        waitStages = calloc(waitSemaphoreCount, sizeof(VkPipelineStageFlags));
        if (!waitStages) {
            vulkanWrapper.vkDestroyFence(swapchain->device, fence, NULL);
            return -2;
        }
        for (uint32_t i = 0; i < waitSemaphoreCount; i++) waitStages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }

    VkSubmitInfo submitInfo = {0};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = waitSemaphoreCount;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;

    result = vulkanWrapper.vkQueueSubmit(swapchain->queue, 1, &submitInfo, fence);
    MEMFREE(waitStages);
    if (result != VK_SUCCESS) {
        vulkanWrapper.vkDestroyFence(swapchain->device, fence, NULL);
        return -2;
    }

    int fenceFd = -1;
    if (canExportFence) {
        VkFenceGetFdInfoKHR getFdInfo = {0};
        getFdInfo.sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR;
        getFdInfo.fence = fence;
        getFdInfo.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
        result = vulkanWrapper.vkGetFenceFd(swapchain->device, &getFdInfo, &fenceFd);
    }

    if (!canExportFence || result != VK_SUCCESS || fenceFd < 0) {
        result = vulkanWrapper.vkWaitForFences(swapchain->device, 1, &fence, VK_TRUE, UINT64_MAX);
        fenceFd = result == VK_SUCCESS ? -1 : -2;
    }

    if (!swapchain->presentationDiagnosticsLogged) {
        __android_log_print(fenceFd >= 0 ? ANDROID_LOG_INFO : ANDROID_LOG_WARN,
                            "uDroidVortekWSI",
                            "present synchronization: %s waitSemaphores=%u",
                            fenceFd >= 0 ? "sync-file fence" :
                            (fenceFd == -1 ? "CPU fence wait fallback" : "failed"),
                            waitSemaphoreCount);
        swapchain->presentationDiagnosticsLogged = true;
    }

    vulkanWrapper.vkDestroyFence(swapchain->device, fence, NULL);
    return fenceFd;
}

VkResult XWindowSwapchain_presentImage(XWindowSwapchain* swapchain, uint32_t imageIndex, int acquireFenceFd) {
    if (imageIndex >= swapchain->imageCount) {
        if (acquireFenceFd >= 0) close(acquireFenceFd);
        return VK_ERROR_OUT_OF_DATE_KHR;
    }

    if (swapchain->managedBuffers) {
        (*swapchain->jmethods->env)->CallVoidMethod(swapchain->jmethods->env, swapchain->jmethods->obj,
                                                    swapchain->jmethods->presentWindowHardwareBuffer,
                                                    swapchain->windowId,
                                                    (jlong)swapchain->images[imageIndex].hardwareBuffer,
                                                    acquireFenceFd);
    }
    else {
        (*swapchain->jmethods->env)->CallVoidMethod(swapchain->jmethods->env, swapchain->jmethods->obj,
                                                    swapchain->jmethods->updateWindowContent, swapchain->windowId);
    }
    return VK_SUCCESS;
}
