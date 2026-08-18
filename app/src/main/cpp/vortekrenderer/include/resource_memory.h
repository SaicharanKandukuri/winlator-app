#ifndef VORTEK_RESOURCE_MEMORY_H
#define VORTEK_RESOURCE_MEMORY_H

#include <android/hardware_buffer.h>

#include "vortek.h"

typedef enum ResourceMemoryType {
    RESOURCE_MEMORY_TYPE_AUTO,
    RESOURCE_MEMORY_TYPE_OPAQUE_FD,
    RESOURCE_MEMORY_TYPE_DMA_BUF,
    RESOURCE_MEMORY_TYPE_AHARDWAREBUFFER,
    RESOURCE_MEMORY_TYPE_STAGING,
    RESOURCE_MEMORY_TYPE_HOST_POINTER
} ResourceMemoryType;

typedef struct ResourceMemory {
    int fd;
    AHardwareBuffer* hardwareBuffer;
    VkBuffer buffer;
    VkDevice device;
    VkDeviceMemory memory;
    VkDeviceSize allocationSize;
    void* sharedMapping;
    void* nativeMapping;
    uint64_t* sharedPageHashes;
    size_t sharedPageCount;
    bool staged;
    bool hostImported;
    bool guestMapped;
    bool dmaBufNeedsSync;
} ResourceMemory;

extern ResourceMemory* ResourceMemory_allocate(VkContext* context, VkDevice device, VkMemoryAllocateInfo* memoryInfo);
extern void ResourceMemory_free(VkContext* context, VkDevice device, ResourceMemory* resourceMemory);
extern VkResult ResourceMemory_enableStaging(ResourceMemory* resourceMemory);
extern VkResult ResourceMemory_syncMappedToDevice(VkContext* context);
extern VkResult ResourceMemory_syncMappedToGuest(VkContext* context);

#endif
