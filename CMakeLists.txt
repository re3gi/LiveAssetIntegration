cmake_minimum_required(VERSION 3.16)
project(LiveAssetIntegration C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# ──────────────────── Dependencies ────────────────────

# Vulkan Headers (vendored from Khronos)
set(VULKAN_HEADERS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/Vulkan-Headers/include)

# Vulkan Loader (find .so.1 on system)
find_library(VULKAN_LIB NAMES vulkan vulkan.1
    PATHS /usr/lib64 /usr/lib
    NO_DEFAULT_PATH
)
if(NOT VULKAN_LIB)
    # Try the versioned name directly
    find_file(VULKAN_SO NAMES libvulkan.so.1
        PATHS /usr/lib64 /usr/lib
        NO_DEFAULT_PATH
    )
    if(VULKAN_SO)
        set(VULKAN_LIB ${VULKAN_SO})
    else()
        message(FATAL_ERROR "Could not find libvulkan.so or libvulkan.so.1")
    endif()
endif()
message(STATUS "Vulkan loader: ${VULKAN_LIB}")

include(FetchContent)

# VulkanMemoryAllocator (header-only, fetched dynamically)
FetchContent_Declare(
    VulkanMemoryAllocator
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG        v3.0.1
)
FetchContent_GetProperties(VulkanMemoryAllocator)
if(NOT vulkanmemoryallocator_POPULATED)
    FetchContent_Populate(VulkanMemoryAllocator)
endif()
set(VMA_INCLUDE_DIR ${vulkanmemoryallocator_SOURCE_DIR}/include)

# stb_image (vendored single-header)
set(STB_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb)

# ──────────────────── Core Library ────────────────────

add_library(lai_core SHARED
    src/lai_ipc.c
    src/lai_vulkan.c
    src/lai_producer.c
    src/lai_consumer.c
    src/lai_vma_impl.cpp
)

target_include_directories(lai_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${VMA_INCLUDE_DIR}>
    $<BUILD_INTERFACE:${STB_INCLUDE_DIR}>
    $<BUILD_INTERFACE:${VULKAN_HEADERS_DIR}>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(lai_core PUBLIC
    ${VULKAN_LIB}
)

# Ensure VMA sees VK_KHR_external_memory
target_compile_definitions(lai_core PUBLIC
    VMA_EXTERNAL_MEMORY=1
)

# ──────────────────── Examples ────────────────────

add_executable(lai_producer examples/producer_main.c)
target_link_libraries(lai_producer PRIVATE lai_core)

add_executable(lai_consumer examples/consumer_main.c)
target_link_libraries(lai_consumer PRIVATE lai_core)

# ──────────────────── Install ────────────────────

include(CMakePackageConfigHelpers)

install(TARGETS lai_core EXPORT LAITargets
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
    RUNTIME DESTINATION bin
    INCLUDES DESTINATION include
)

install(TARGETS lai_producer lai_consumer
    RUNTIME DESTINATION bin
)

install(DIRECTORY include/ DESTINATION include)

install(EXPORT LAITargets
    FILE LAITargets.cmake
    NAMESPACE LAI::
    DESTINATION lib/cmake/LAI
)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/LAIConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/LAIConfig.cmake
    INSTALL_DESTINATION lib/cmake/LAI
)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/LAIConfig.cmake
    DESTINATION lib/cmake/LAI
)
