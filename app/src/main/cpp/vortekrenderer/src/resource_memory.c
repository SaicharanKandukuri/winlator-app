#include "resource_memory.h"
#include "sysvshared_memory.h"
#include "vulkan_helper.h"
#include "dma_utils.h"

extern int AHardwareBuffer_getFd(AHardwareBuffer* hardwareBuffer);
extern DeviceMemoryInfo deviceMemoryInfo;

#define STAGING_PAGE_SIZE 4096

static uint64_t hashStagingPage(const uint8_t* data, size_t size) {
    uint64_t hash = 1469598103934665603ULL;
    for (size_t i = 0; i < size; i++) {
        hash ^= data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static ResourceMemory* internalAllocate() {
    ResourceMemory* resourceMemory = calloc(1, sizeof(ResourceMemory));
    resourceMemory->buffer = VK_NULL_HANDLE;
    resourceMemory->memory = VK_NULL_HANDLE;
    resourceMemory->device = VK_NULL_HANDLE;
    resourceMemory->fd = -1;
    return resourceMemory;
}

static AHardwareBuffer* allocateHardwareBuffer(int size) {
    AHardwareBuffer_Desc buffDesc = {0};
    buffDesc.width = size;
    buffDesc.height = 1;
    buffDesc.layers = 1;
    buffDesc.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN |
                     AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                     AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER;
    buffDesc.format = AHARDWAREBUFFER_FORMAT_BLOB;

    AHardwareBuffer* hardwareBuffer = NULL;
    AHardwareBuffer_allocate(&buffDesc, &hardwareBuffer);

    return hardwareBuffer;
}

static bool findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required,
                           uint32_t* memoryTypeIndex) {
    for (uint32_t i = 0; i < deviceMemoryInfo.memoryTypeCount; i++) {
        if ((typeBits & (1u << i)) &&
            (deviceMemoryInfo.memoryTypes[i].propertyFlags & required) == required) {
            *memoryTypeIndex = i;
            return true;
        }
    }
    return false;
}

static VkDeviceSize alignAllocationSize(VkDeviceSize size, VkDeviceSize alignment) {
    if (alignment <= 1) return size;
    VkDeviceSize remainder = size % alignment;
    return remainder ? size + alignment - remainder : size;
}

static VkResult allocateStagedMemory(ResourceMemory* resourceMemory,
                                     VkMemoryAllocateInfo* memoryInfo) {
    VkResult result = vulkanWrapper.vkAllocateMemory(resourceMemory->device,
                                                      memoryInfo, NULL,
                                                      &resourceMemory->memory);
    if (result == VK_SUCCESS) {
        resourceMemory->allocationSize = memoryInfo->allocationSize;
        resourceMemory->staged = true;
    }
    return result;
}

static VkResult allocateHostPointerMemory(VkContext* context,
                                          ResourceMemory* resourceMemory,
                                          VkMemoryAllocateInfo* memoryInfo) {
    if (!context->hasExternalMemoryHost ||
        !vulkanWrapper.vkGetMemoryHostPointerPropertiesEXT)
        return VK_ERROR_EXTENSION_NOT_PRESENT;

    VkDeviceSize alignment = MAX(context->externalMemoryHostAlignment,
                                 (VkDeviceSize)STAGING_PAGE_SIZE);
    VkDeviceSize allocationSize = alignAllocationSize(memoryInfo->allocationSize,
                                                       alignment);
    if (allocationSize > INT64_MAX) return VK_ERROR_OUT_OF_HOST_MEMORY;

    int fd = ashmemCreateRegion("vortek-host-memory", allocationSize);
    if (fd < 0) return VK_ERROR_OUT_OF_HOST_MEMORY;

    void* mapping = mmap(NULL, allocationSize, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        close(fd);
        return VK_ERROR_MEMORY_MAP_FAILED;
    }

    VkMemoryHostPointerPropertiesEXT hostProperties = {0};
    hostProperties.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT;
    VkResult result = vulkanWrapper.vkGetMemoryHostPointerPropertiesEXT(
        resourceMemory->device,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
        mapping, &hostProperties);
    if (result != VK_SUCCESS) goto error;

    uint32_t memoryTypeIndex = 0;
    VkMemoryPropertyFlags originalFlags =
        getMemoryPropertyFlags(memoryInfo->memoryTypeIndex);
    VkMemoryPropertyFlags requestedHostFlags = originalFlags &
        (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
         VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    bool foundMemoryType = findMemoryType(hostProperties.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       &memoryTypeIndex) ||
        findMemoryType(hostProperties.memoryTypeBits,
                       requestedHostFlags,
                       &memoryTypeIndex) ||
        findMemoryType(hostProperties.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                       &memoryTypeIndex);
    if (!foundMemoryType) {
        result = VK_ERROR_FEATURE_NOT_PRESENT;
        goto error;
    }

    VkImportMemoryHostPointerInfoEXT importInfo = {0};
    importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT;
    importInfo.pNext = memoryInfo->pNext;
    importInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    importInfo.pHostPointer = mapping;

    VkMemoryAllocateInfo hostMemoryInfo = *memoryInfo;
    hostMemoryInfo.pNext = &importInfo;
    hostMemoryInfo.allocationSize = allocationSize;
    hostMemoryInfo.memoryTypeIndex = memoryTypeIndex;
    static uint32_t hostAllocationLogs;
    if (hostAllocationLogs++ < 8) {
        __android_log_print(
            ANDROID_LOG_INFO, "uDroidVortekMemory",
            "host allocation size=%llu typeBits=0x%x requestedType=%u flags=0x%x selectedType=%u flags=0x%x",
            (unsigned long long)allocationSize,
            hostProperties.memoryTypeBits,
            memoryInfo->memoryTypeIndex, originalFlags,
            memoryTypeIndex, getMemoryPropertyFlags(memoryTypeIndex));
    }
    result = vulkanWrapper.vkAllocateMemory(resourceMemory->device,
                                             &hostMemoryInfo, NULL,
                                             &resourceMemory->memory);
    if (result != VK_SUCCESS) goto error;

    // Host pointer imports are inherently resident in host address space, but
    // Vulkan only permits vkFlushMappedMemoryRanges/vkInvalidateMappedMemoryRanges
    // after an explicit map. Keep this mapping solely for cache maintenance;
    // the guest continues to access the shared fd directly.
    result = vulkanWrapper.vkMapMemory(resourceMemory->device,
                                       resourceMemory->memory, 0,
                                       allocationSize, 0,
                                       &resourceMemory->nativeMapping);
    if (result != VK_SUCCESS) {
        vulkanWrapper.vkFreeMemory(resourceMemory->device,
                                   resourceMemory->memory, NULL);
        resourceMemory->memory = VK_NULL_HANDLE;
        goto error;
    }

    resourceMemory->fd = fd;
    resourceMemory->sharedMapping = mapping;
    resourceMemory->allocationSize = allocationSize;
    resourceMemory->hostImported = true;
    return VK_SUCCESS;

error:
    munmap(mapping, allocationSize);
    close(fd);
    return result;
}

ResourceMemory* ResourceMemory_allocate(VkContext* context, VkDevice device, VkMemoryAllocateInfo* memoryInfo) {
    uint64_t maxAllocationSize = (VkDeviceSize)context->maxDeviceMemory << 20;
    if (maxAllocationSize == 0) maxAllocationSize = deviceMemoryInfo.maxAllocationSize;
    if ((context->totalAllocationSize + memoryInfo->allocationSize) >= maxAllocationSize) return NULL;

    VkResult result;
    ResourceMemory* resourceMemory = internalAllocate();
    resourceMemory->device = device;
    if (isHostVisibleMemory(memoryInfo->memoryTypeIndex)) {
        bool useHostPointer = context->resourceMemoryType == RESOURCE_MEMORY_TYPE_HOST_POINTER ||
            (context->resourceMemoryType == RESOURCE_MEMORY_TYPE_AUTO &&
             context->hasExternalMemoryHost);
        bool useStaging = context->resourceMemoryType == RESOURCE_MEMORY_TYPE_STAGING ||
            (context->resourceMemoryType == RESOURCE_MEMORY_TYPE_AUTO &&
             !context->hasExternalMemoryHost);

        if (useHostPointer) {
            result = allocateHostPointerMemory(context, resourceMemory, memoryInfo);
            if (result != VK_SUCCESS) {
                __android_log_print(ANDROID_LOG_WARN, "uDroidVortekMemory",
                                    "host import failed (%d), using staging",
                                    result);
                result = allocateStagedMemory(resourceMemory, memoryInfo);
            }
            if (result != VK_SUCCESS) goto error;
        }
        else if (useStaging) {
            result = allocateStagedMemory(resourceMemory, memoryInfo);
            if (result != VK_SUCCESS) goto error;
        }
        else {
        bool hasExternalMemoryFd = context->hasExternalMemoryFd;
        bool hasExternalMemoryDMABuf = context->hasExternalMemoryDMABuf;

        switch (context->resourceMemoryType) {
            case RESOURCE_MEMORY_TYPE_OPAQUE_FD:
                hasExternalMemoryFd = true;
                hasExternalMemoryDMABuf = false;
                break;
            case RESOURCE_MEMORY_TYPE_DMA_BUF:
                hasExternalMemoryFd = false;
                hasExternalMemoryDMABuf = true;
                break;
            case RESOURCE_MEMORY_TYPE_AHARDWAREBUFFER:
                hasExternalMemoryFd = false;
                hasExternalMemoryDMABuf = false;
                break;
            case RESOURCE_MEMORY_TYPE_STAGING:
            case RESOURCE_MEMORY_TYPE_HOST_POINTER:
            case RESOURCE_MEMORY_TYPE_AUTO:
                break;
        }

        if (hasExternalMemoryFd) {
            VkExternalMemoryBufferCreateInfo externalMemoryBufferInfo = {0};
            externalMemoryBufferInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
            externalMemoryBufferInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

            VkBufferCreateInfo bufferInfo = {0};
            bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bufferInfo.pNext = &externalMemoryBufferInfo;
            bufferInfo.size = memoryInfo->allocationSize;
            bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                               VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                               VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT |
                               VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT |
                               VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                               VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                               VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
            bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

            result = vulkanWrapper.vkCreateBuffer(device, &bufferInfo, NULL, &resourceMemory->buffer);
            if (result != VK_SUCCESS) goto error;

            VkMemoryRequirements memReqs = {0};
            vulkanWrapper.vkGetBufferMemoryRequirements(device, resourceMemory->buffer, &memReqs);

            VkExportMemoryAllocateInfo exportMemoryInfo = {0};
            exportMemoryInfo.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
            exportMemoryInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

            VkMemoryDedicatedAllocateInfo memoryDedicatedInfo = {0};
            memoryDedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
            memoryDedicatedInfo.pNext = &exportMemoryInfo;
            memoryDedicatedInfo.image = VK_NULL_HANDLE;
            memoryDedicatedInfo.buffer = resourceMemory->buffer;

            memoryInfo->pNext = &memoryDedicatedInfo;
            memoryInfo->allocationSize = memReqs.size;
            result = vulkanWrapper.vkAllocateMemory(device, memoryInfo, NULL, &resourceMemory->memory);
            if (result != VK_SUCCESS) goto error;

            VkMemoryGetFdInfoKHR getFdInfo = {0};
            getFdInfo.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
            getFdInfo.memory = resourceMemory->memory;
            getFdInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

            int fd = -1;
            result = vulkanWrapper.vkGetMemoryFd(device, &getFdInfo, &fd);
            if (result != VK_SUCCESS || fd <= 0) goto error;
            resourceMemory->fd = fd;
        }
        else {
            if ((getMemoryPropertyFlags(memoryInfo->memoryTypeIndex) & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {
                memoryInfo->memoryTypeIndex = getMemoryTypeIndex(0x7FFFFFFF, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            }

            bool useExternalMemoryAHB = !hasExternalMemoryDMABuf;
            if (hasExternalMemoryDMABuf) {
                bool uncached = false;
                int fd = dmabuf_alloc_with_cache_status(
                    memoryInfo->allocationSize, &uncached);
                if (fd > 0) {
                    VkMemoryFdPropertiesKHR fdProperties = {0};
                    fdProperties.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR;
                    result = vulkanWrapper.vkGetMemoryFdProperties
                        ? vulkanWrapper.vkGetMemoryFdProperties(
                              device,
                              VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                              fd, &fdProperties)
                        : VK_ERROR_EXTENSION_NOT_PRESENT;

                    uint32_t requestedMemoryType = memoryInfo->memoryTypeIndex;
                    VkMemoryPropertyFlags requestedFlags =
                        getMemoryPropertyFlags(requestedMemoryType);
                    uint32_t selectedMemoryType = 0;
                    bool foundMemoryType = result == VK_SUCCESS &&
                        (findMemoryType(fdProperties.memoryTypeBits,
                                        requestedFlags,
                                        &selectedMemoryType) ||
                         findMemoryType(fdProperties.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        &selectedMemoryType) ||
                         findMemoryType(fdProperties.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                        &selectedMemoryType));

                    if (foundMemoryType) {
                        int dupFd = dup(fd);
                        VkImportMemoryFdInfoKHR memoryImportInfo = {0};
                        memoryImportInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
                        memoryImportInfo.fd = dupFd;
                        memoryImportInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

                        memoryInfo->pNext = &memoryImportInfo;
                        memoryInfo->memoryTypeIndex = selectedMemoryType;
                        result = vulkanWrapper.vkAllocateMemory(
                            device, memoryInfo, NULL, &resourceMemory->memory);
                        if (result == VK_SUCCESS) {
                            resourceMemory->fd = fd;
                            resourceMemory->dmaBufNeedsSync = !uncached;
                            static uint32_t dmaBufAllocationLogs;
                            if (dmaBufAllocationLogs++ < 8) {
                                __android_log_print(
                                    ANDROID_LOG_INFO, "uDroidVortekMemory",
                                    "DMA-BUF allocation size=%llu uncached=%d typeBits=0x%x requestedType=%u flags=0x%x selectedType=%u flags=0x%x",
                                    (unsigned long long)memoryInfo->allocationSize,
                                    uncached, fdProperties.memoryTypeBits,
                                    requestedMemoryType, requestedFlags,
                                    selectedMemoryType,
                                    getMemoryPropertyFlags(selectedMemoryType));
                            }
                        }
                        else CLOSEFD(dupFd);
                    }

                    if (!foundMemoryType || result != VK_SUCCESS) {
                        CLOSEFD(fd);
                        goto error;
                    }
                }
                else goto error;
            }

            if (useExternalMemoryAHB) {
                AHardwareBuffer* hardwareBuffer = allocateHardwareBuffer(memoryInfo->allocationSize);
                if (!hardwareBuffer) goto error;
                resourceMemory->hardwareBuffer = hardwareBuffer;

                VkAndroidHardwareBufferPropertiesANDROID hardwareBufferProperties = {0};
                hardwareBufferProperties.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
                result = vulkanWrapper.vkGetAndroidHardwareBufferPropertiesANDROID(
                        device, hardwareBuffer, &hardwareBufferProperties);
                if (result != VK_SUCCESS) goto error;

                memoryInfo->allocationSize = hardwareBufferProperties.allocationSize;
                uint32_t requestedMemoryType = memoryInfo->memoryTypeIndex;
                VkMemoryPropertyFlags requestedFlags =
                    getMemoryPropertyFlags(requestedMemoryType);
                uint32_t selectedMemoryType = 0;
                bool foundMemoryType =
                    findMemoryType(hardwareBufferProperties.memoryTypeBits,
                                   requestedFlags, &selectedMemoryType) ||
                    findMemoryType(hardwareBufferProperties.memoryTypeBits,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   &selectedMemoryType) ||
                    findMemoryType(hardwareBufferProperties.memoryTypeBits,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                   &selectedMemoryType);
                if (!foundMemoryType) {
                    result = VK_ERROR_FEATURE_NOT_PRESENT;
                    goto error;
                }
                memoryInfo->memoryTypeIndex = selectedMemoryType;

                static uint32_t ahbAllocationLogs;
                if (ahbAllocationLogs++ < 8) {
                    __android_log_print(
                        ANDROID_LOG_INFO, "uDroidVortekMemory",
                        "AHB allocation size=%llu typeBits=0x%x requestedType=%u flags=0x%x selectedType=%u flags=0x%x",
                        (unsigned long long)memoryInfo->allocationSize,
                        hardwareBufferProperties.memoryTypeBits,
                        requestedMemoryType, requestedFlags,
                        selectedMemoryType,
                        getMemoryPropertyFlags(selectedMemoryType));
                }

                int hardwareBufferFd = AHardwareBuffer_getFd(hardwareBuffer);
                if (hardwareBufferFd <= 0) goto error;
                int fd = dup(hardwareBufferFd);
                if (fd < 0) goto error;

                VkImportAndroidHardwareBufferInfoANDROID memoryImportInfo = {0};
                memoryImportInfo.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
                memoryImportInfo.buffer = hardwareBuffer;

                memoryInfo->pNext = &memoryImportInfo;
                result = vulkanWrapper.vkAllocateMemory(device, memoryInfo, NULL, &resourceMemory->memory);
                if (result != VK_SUCCESS) {
                    close(fd);
                    goto error;
                }
                resourceMemory->fd = fd;
                resourceMemory->dmaBufNeedsSync = true;

                int syncResult = dmabuf_sync(resourceMemory->fd,
                                             DMA_BUF_SYNC_START |
                                             DMA_BUF_SYNC_RW);
                if (syncResult != 0) {
                    static bool loggedDmaBufStartFailure;
                    if (!loggedDmaBufStartFailure) {
                        loggedDmaBufStartFailure = true;
                        __android_log_print(
                            ANDROID_LOG_WARN, "uDroidVortekMemory",
                            "AHB DMA-BUF CPU access start failed result=%d errno=%d",
                            syncResult, errno);
                    }
                }
            }
        }
        }
    }
    else {
        result = vulkanWrapper.vkAllocateMemory(device, memoryInfo, NULL, &resourceMemory->memory);
        if (result != VK_SUCCESS) goto error;
    }

    if (resourceMemory->allocationSize == 0)
        resourceMemory->allocationSize = memoryInfo->allocationSize;
    if (result == VK_SUCCESS)
        context->totalAllocationSize += resourceMemory->allocationSize;
    pthread_mutex_lock(&context->resourceMemoriesMutex);
    ArrayList_add(&context->resourceMemories, resourceMemory);
    pthread_mutex_unlock(&context->resourceMemoriesMutex);
    return resourceMemory;

error:
    ResourceMemory_free(context, device, resourceMemory);
    return NULL;
}

void ResourceMemory_free(VkContext* context, VkDevice device, ResourceMemory* resourceMemory) {
    if (!resourceMemory) return;

    pthread_mutex_lock(&context->resourceMemoriesMutex);
    ArrayList_remove(&context->resourceMemories, resourceMemory);
    pthread_mutex_unlock(&context->resourceMemoriesMutex);

    if (resourceMemory->buffer) {
        vulkanWrapper.vkDestroyBuffer(device, resourceMemory->buffer, NULL);
        resourceMemory->buffer = VK_NULL_HANDLE;
    }

    if (resourceMemory->nativeMapping) {
        vulkanWrapper.vkUnmapMemory(resourceMemory->device, resourceMemory->memory);
        resourceMemory->nativeMapping = NULL;
    }
    MEMFREE(resourceMemory->sharedPageHashes);
    resourceMemory->sharedPageCount = 0;

    if (resourceMemory->memory) {
        vulkanWrapper.vkFreeMemory(device, resourceMemory->memory, NULL);
        resourceMemory->memory = VK_NULL_HANDLE;

        uint64_t totalAllocationSize = context->totalAllocationSize;
        totalAllocationSize = totalAllocationSize > resourceMemory->allocationSize ? (totalAllocationSize - resourceMemory->allocationSize) : 0;
        context->totalAllocationSize = totalAllocationSize;
    }

    // VK_EXT_external_memory_host requires the imported pointer to remain valid
    // until the corresponding VkDeviceMemory has been freed.
    if (resourceMemory->sharedMapping) {
        munmap(resourceMemory->sharedMapping, resourceMemory->allocationSize);
        resourceMemory->sharedMapping = NULL;
    }
    resourceMemory->hostImported = false;
    CLOSEFD(resourceMemory->fd);

    if (resourceMemory->hardwareBuffer) {
        AHardwareBuffer_release(resourceMemory->hardwareBuffer);
        resourceMemory->hardwareBuffer = NULL;
    }

    resourceMemory->allocationSize = 0;
    MEMFREE(resourceMemory);
}

VkResult ResourceMemory_enableStaging(ResourceMemory* resourceMemory) {
    if (!resourceMemory || !resourceMemory->staged) return VK_ERROR_MEMORY_MAP_FAILED;
    if (resourceMemory->fd >= 0 && resourceMemory->sharedMapping && resourceMemory->nativeMapping)
        return VK_SUCCESS;

    resourceMemory->fd = ashmemCreateRegion("vortek-resource-memory", resourceMemory->allocationSize);
    if (resourceMemory->fd < 0) return VK_ERROR_OUT_OF_HOST_MEMORY;

    resourceMemory->sharedMapping = mmap(NULL, resourceMemory->allocationSize,
                                         PROT_READ | PROT_WRITE, MAP_SHARED,
                                         resourceMemory->fd, 0);
    if (resourceMemory->sharedMapping == MAP_FAILED) {
        resourceMemory->sharedMapping = NULL;
        CLOSEFD(resourceMemory->fd);
        return VK_ERROR_MEMORY_MAP_FAILED;
    }

    VkResult result = vulkanWrapper.vkMapMemory(resourceMemory->device,
                                                resourceMemory->memory, 0,
                                                resourceMemory->allocationSize,
                                                0, &resourceMemory->nativeMapping);
    if (result != VK_SUCCESS) {
        munmap(resourceMemory->sharedMapping, resourceMemory->allocationSize);
        resourceMemory->sharedMapping = NULL;
        CLOSEFD(resourceMemory->fd);
        return result;
    }

    resourceMemory->sharedPageCount =
        (resourceMemory->allocationSize + STAGING_PAGE_SIZE - 1) / STAGING_PAGE_SIZE;
    resourceMemory->sharedPageHashes = calloc(resourceMemory->sharedPageCount,
                                               sizeof(uint64_t));
    if (!resourceMemory->sharedPageHashes) {
        vulkanWrapper.vkUnmapMemory(resourceMemory->device, resourceMemory->memory);
        resourceMemory->nativeMapping = NULL;
        munmap(resourceMemory->sharedMapping, resourceMemory->allocationSize);
        resourceMemory->sharedMapping = NULL;
        CLOSEFD(resourceMemory->fd);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }

    return VK_SUCCESS;
}

static VkResult syncMapped(VkContext* context, bool toDevice) {
    VkResult result = VK_SUCCESS;
    pthread_mutex_lock(&context->resourceMemoriesMutex);

    for (int i = 0; i < context->resourceMemories.size; i++) {
        ResourceMemory* resourceMemory = context->resourceMemories.elements[i];

        if (resourceMemory->dmaBufNeedsSync && resourceMemory->fd >= 0 &&
            resourceMemory->guestMapped) {
            int syncResult = dmabuf_sync(
                resourceMemory->fd,
                (toDevice ? DMA_BUF_SYNC_END : DMA_BUF_SYNC_START) |
                DMA_BUF_SYNC_RW);
            if (syncResult != 0) {
                static bool loggedDmaBufSyncFailure;
                if (!loggedDmaBufSyncFailure) {
                    loggedDmaBufSyncFailure = true;
                    __android_log_print(
                        ANDROID_LOG_WARN, "uDroidVortekMemory",
                        "AHB DMA-BUF sync failed result=%d errno=%d",
                        syncResult, errno);
                }
            }
            continue;
        }

        if (resourceMemory->hostImported && resourceMemory->nativeMapping &&
            resourceMemory->allocationSize > 0 && resourceMemory->guestMapped) {
            VkMappedMemoryRange range = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = resourceMemory->memory,
                .offset = 0,
                .size = VK_WHOLE_SIZE
            };
            __sync_synchronize();
            result = toDevice
                ? vulkanWrapper.vkFlushMappedMemoryRanges(
                      resourceMemory->device, 1, &range)
                : vulkanWrapper.vkInvalidateMappedMemoryRanges(
                      resourceMemory->device, 1, &range);
            if (result != VK_SUCCESS) break;
            continue;
        }

        if (!resourceMemory->staged || !resourceMemory->sharedMapping ||
            !resourceMemory->nativeMapping || resourceMemory->allocationSize == 0)
            continue;

        if (toDevice) {
            size_t dirtyPages = 0;
            const uint8_t* shared = resourceMemory->sharedMapping;
            uint8_t* native = resourceMemory->nativeMapping;
            for (size_t page = 0; page < resourceMemory->sharedPageCount; page++) {
                size_t offset = page * STAGING_PAGE_SIZE;
                size_t size = MIN((VkDeviceSize)STAGING_PAGE_SIZE,
                                  resourceMemory->allocationSize - offset);
                uint64_t hash = hashStagingPage(shared + offset, size);
                if (hash == resourceMemory->sharedPageHashes[page]) continue;

                memcpy(native + offset, shared + offset, size);
                resourceMemory->sharedPageHashes[page] = hash;
                dirtyPages++;
            }

            if (dirtyPages > 0) {
                VkMappedMemoryRange range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = resourceMemory->memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE
                };
                result = vulkanWrapper.vkFlushMappedMemoryRanges(resourceMemory->device, 1, &range);
            }
        }
        else {
            VkMappedMemoryRange range = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = resourceMemory->memory,
                .offset = 0,
                .size = VK_WHOLE_SIZE
            };
            result = vulkanWrapper.vkInvalidateMappedMemoryRanges(resourceMemory->device, 1, &range);
            if (result == VK_SUCCESS) {
                memcpy(resourceMemory->sharedMapping, resourceMemory->nativeMapping,
                       resourceMemory->allocationSize);
                const uint8_t* shared = resourceMemory->sharedMapping;
                for (size_t page = 0; page < resourceMemory->sharedPageCount; page++) {
                    size_t offset = page * STAGING_PAGE_SIZE;
                    size_t size = MIN((VkDeviceSize)STAGING_PAGE_SIZE,
                                      resourceMemory->allocationSize - offset);
                    resourceMemory->sharedPageHashes[page] = hashStagingPage(shared + offset, size);
                }
            }
        }

        if (result != VK_SUCCESS) break;
    }

    pthread_mutex_unlock(&context->resourceMemoriesMutex);
    return result;
}

VkResult ResourceMemory_syncMappedToDevice(VkContext* context) {
    return syncMapped(context, true);
}

VkResult ResourceMemory_syncMappedToGuest(VkContext* context) {
    return syncMapped(context, false);
}
