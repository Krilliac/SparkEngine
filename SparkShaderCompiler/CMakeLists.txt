# ============================================================================
# SparkShaderCompiler - Standalone Offline Shader Compilation Tool
# ============================================================================
#
# Uses the RHI cross-compilation pipeline to compile shaders for any
# supported backend (D3D11, Vulkan, OpenGL) from the command line.
#
# Build:
#   cmake --build . --target SparkShaderCompiler
#
# ============================================================================

if(NOT DEFINED SPARK_ENGINE_VERSION OR SPARK_ENGINE_VERSION STREQUAL "")
    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/SparkWindowsVersionInfo.cmake")
    spark_resolve_engine_version(SPARK_ENGINE_VERSION)
endif()

set(COMPILER_SOURCES
    src/main.cpp
    src/BatchOutputPath.h
)

# RHI sources needed for shader compilation
set(RHI_SOURCES
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/RHIFactory.cpp"
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Utils/DebugHookManager.cpp"
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Utils/Logger.cpp"
    # WineDetection.cpp is a hard dependency of RHIFactory since
    # GetRecommendedBackend() now calls IsRunningUnderGvisor() to auto-select
    # NullRHIDevice under gVisor. See
    # .claude/knowledge/wine-role-and-fallback-tiers-2026-04-14.md action item #4.
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Utils/WineDetection.cpp"
    # D3D11Device.cpp reports resource tracking and draw-call validation to
    # RHIValidationLayer. In Release the layer is header-inline no-ops, but in
    # Debug (#ifndef NDEBUG) the methods live in this .cpp; without it the Debug
    # link of this standalone tool failed with LNK2019 (build-windows-vs2022 Debug).
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/RHIValidationLayer.cpp"
)

# Backend implementation files (needed by RHIFactory::CreateDevice)
if(WIN32)
    list(APPEND RHI_SOURCES
        "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/D3D11/D3D11Device.cpp"
    )
    # D3D12 backend requires MSVC-era headers — MinGW's d3d12.h is too old
    if(NOT MINGW)
        list(APPEND RHI_SOURCES
            "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/D3D12/D3D12Device.cpp"
            "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/D3D12/D3D12CommandList.cpp"
            # Descriptor heap allocator, shader-visible page pool and the
            # D3D12CommandList binding methods (destructor, Set* overrides)
            # live here; D3D12Device.cpp needs all of them to link.
            "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/D3D12/D3D12DescriptorHeap.cpp"
        )
    endif()
endif()

if(SPARK_VULKAN_AVAILABLE)
    list(APPEND RHI_SOURCES
        "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/Vulkan/VulkanDevice.cpp"
        "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/Vulkan/VulkanLoader.cpp"
        "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/Vulkan/VulkanCommandList.cpp"
        "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/Vulkan/VulkanFormatHelpers.cpp"
        "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/Vulkan/VulkanSwapChain.cpp"
    )
endif()

if(SPARK_OPENGL_AVAILABLE)
    list(APPEND RHI_SOURCES
        "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI/OpenGL/OpenGLDevice.cpp"
    )
endif()

add_executable(SparkShaderCompiler
    ${COMPILER_SOURCES}
    ${RHI_SOURCES}
)

target_include_directories(SparkShaderCompiler PRIVATE
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source/Graphics/RHI"
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source"
    # Core/PlatformTypes.h forwards to <Spark/Detail/PlatformTypes.h> in the SDK.
    "${CMAKE_SOURCE_DIR}/SparkSDK/Include"
)

target_compile_features(SparkShaderCompiler PRIVATE cxx_std_23)
target_compile_definitions(SparkShaderCompiler PRIVATE
    SPARK_SHADER_COMPILER_VERSION=\"${SPARK_ENGINE_VERSION}\"
)

# Platform-specific link libraries and definitions
if(WIN32)
    set(_SHADER_LIBS d3d11 dxgi dxguid d3dcompiler dbghelp)
    if(NOT MINGW)
        list(APPEND _SHADER_LIBS d3d12 opengl32)
    endif()
    target_link_libraries(SparkShaderCompiler PRIVATE ${_SHADER_LIBS})
    target_compile_definitions(SparkShaderCompiler PRIVATE SPARK_PLATFORM_WINDOWS WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MINGW)
        target_link_options(SparkShaderCompiler PRIVATE -municode)
        target_compile_definitions(SparkShaderCompiler PRIVATE SPARK_NO_D3D12)
    endif()
else()
    find_package(Threads QUIET)
    if(Threads_FOUND)
        target_link_libraries(SparkShaderCompiler PRIVATE Threads::Threads)
    endif()
    if(APPLE)
        target_compile_definitions(SparkShaderCompiler PRIVATE SPARK_PLATFORM_MACOS)
    else()
        target_compile_definitions(SparkShaderCompiler PRIVATE SPARK_PLATFORM_LINUX)
    endif()
endif()

# Vulkan backend for shader compilation
if(SPARK_VULKAN_AVAILABLE)
    target_compile_definitions(SparkShaderCompiler PRIVATE SPARK_VULKAN_SUPPORT)
    if(CMAKE_DL_LIBS)
        target_link_libraries(SparkShaderCompiler PRIVATE ${CMAKE_DL_LIBS})
    endif()
    if(Vulkan_FOUND)
        target_link_libraries(SparkShaderCompiler PRIVATE Vulkan::Vulkan)
    else()
        target_include_directories(SparkShaderCompiler PRIVATE "${Vulkan_INCLUDE_DIR}")
        target_link_libraries(SparkShaderCompiler PRIVATE "${Vulkan_LIBRARY}")
    endif()
endif()

# OpenGL backend for shader compilation
if(SPARK_OPENGL_AVAILABLE)
    target_compile_definitions(SparkShaderCompiler PRIVATE SPARK_OPENGL_SUPPORT)
    if(GLAD_FOUND)
        target_link_libraries(SparkShaderCompiler PRIVATE glad)
    endif()
    if(NOT WIN32)
        find_package(X11 QUIET)
        if(X11_FOUND)
            target_link_libraries(SparkShaderCompiler PRIVATE X11::X11)
        endif()
        target_link_libraries(SparkShaderCompiler PRIVATE OpenGL::GL)
    endif()
endif()

set_target_properties(SparkShaderCompiler PROPERTIES
    FOLDER "Tools"
)
