/*
 * LiveAssetIntegration — lai_vma_impl.cpp
 *
 * Single compilation unit for VulkanMemoryAllocator.
 * VMA requires C++ to compile, so we isolate it here.
 */

#define VMA_IMPLEMENTATION
#define VMA_EXTERNAL_MEMORY 1
#include <cstdio>
#include "vk_mem_alloc.h"
