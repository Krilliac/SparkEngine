cmake_minimum_required(VERSION 3.24)
project(Cinderfall LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Cinderfall needs the x64 Windows MSVC build of SparkEngine.")
endif()
if(CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_CONFIGURATION_TYPES "Release")
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR "Configure with -DCMAKE_BUILD_TYPE=Release to match SparkEngineLib.")
endif()

get_filename_component(SPARK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(SPARK_BUILD_DIR "${SPARK_ROOT}/build" CACHE PATH "Matching SparkEngine Ninja Multi-Config build tree")
set(SPARK_LIB_DIR "${SPARK_BUILD_DIR}/lib/Release")
if(NOT EXISTS "${SPARK_LIB_DIR}/SparkEngineLib.lib")
    message(FATAL_ERROR "Set SPARK_BUILD_DIR to the existing build containing lib/Release/SparkEngineLib.lib")
endif()

add_executable(Cinderfall Cinderfall.cpp Fracture.cpp Eleven.cpp)
# Match the compile-time options of SparkEngine's Release Jolt.lib.
set_source_files_properties(Fracture.cpp PROPERTIES COMPILE_DEFINITIONS
    "JPH_DEBUG_RENDERER;JPH_OBJECT_STREAM;JPH_PROFILE_ENABLED;JPH_USE_CPU_COMPUTE;JPH_USE_DX12;JPH_USE_DXC")
target_include_directories(Cinderfall SYSTEM PRIVATE "${SPARK_ROOT}/ThirdParty/Physics/JoltPhysics")
target_compile_features(Cinderfall PRIVATE cxx_std_23)
target_compile_options(Cinderfall PRIVATE /Zc:__cplusplus /Zc:preprocessor /permissive- /bigobj /utf-8)
target_compile_definitions(Cinderfall PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX SPARK_PLATFORM_WINDOWS
    SPARK_BUILD_RELEASE SPARK_HARDWARE_RT=1 SPARK_HYBRID_RT=1)
target_include_directories(Cinderfall PRIVATE "${SPARK_ROOT}/SparkEngine/Source"
    "${SPARK_ROOT}/SparkSDK/Include" "${SPARK_BUILD_DIR}/generated/include")
# Use the existing static library and its Release link dependencies. No engine rebuild.
target_link_directories(Cinderfall PRIVATE "${SPARK_LIB_DIR}")
target_link_libraries(Cinderfall PRIVATE "${SPARK_LIB_DIR}/SparkEngineLib.lib"
    spark_sodium angelscript zstd tinyobjloader stb_image
    cgltf miniaudio tinyexr miniz Jolt Recast Detour glad dxgi d3d11 d3d12 d3dcompiler dxguid dxcompiler
    bcrypt winmm dbghelp xaudio2_8 ws2_32 wsock32 crypt32 wldap32 normaliz legacy_stdio_definitions opengl32)

# Stage includes as well as the entry point, even after shader-only edits.
file(GLOB shaders CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.hlsl" "${CMAKE_CURRENT_SOURCE_DIR}/*.hlsli")
add_custom_target(CinderfallShaders
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:Cinderfall>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${shaders} "$<TARGET_FILE_DIR:Cinderfall>"
    VERBATIM)
add_dependencies(Cinderfall CinderfallShaders)

# Prefer the compiler from the active Windows SDK. Keep SM5 usable without DXC.
find_file(DXC_RUNTIME dxcompiler.dll HINTS "$ENV{WindowsSdkDir}/bin/$ENV{WindowsSDKVersion}/x64" NO_DEFAULT_PATH)
if(DXC_RUNTIME)
    get_filename_component(DXC_DIR "${DXC_RUNTIME}" DIRECTORY)
    add_custom_command(TARGET Cinderfall POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${DXC_RUNTIME}" "${DXC_DIR}/dxil.dll" "$<TARGET_FILE_DIR:Cinderfall>" VERBATIM)
endif()
