cmake_minimum_required(VERSION 3.24)
project(Avalanche LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Avalanche needs the x64 Windows MSVC build of SparkEngine.")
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

add_executable(Avalanche Avalanche.cpp ../../SparkEditor/Source/Terrain/TerrainData.cpp)
target_compile_features(Avalanche PRIVATE cxx_std_23)
target_compile_options(Avalanche PRIVATE /Zc:__cplusplus /Zc:preprocessor /permissive- /bigobj /utf-8)
target_compile_definitions(Avalanche PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX SPARK_PLATFORM_WINDOWS
    SPARK_BUILD_RELEASE SPARK_HARDWARE_RT=1 SPARK_HYBRID_RT=1)
target_include_directories(Avalanche PRIVATE ../../SparkEditor/Source "${SPARK_ROOT}/SparkEngine/Source"
    "${SPARK_ROOT}/SparkSDK/Include" "${SPARK_BUILD_DIR}/generated/include")
# Use the existing static library and its Release link dependencies. No engine rebuild.
target_link_directories(Avalanche PRIVATE "${SPARK_LIB_DIR}")
target_link_libraries(Avalanche PRIVATE "${SPARK_LIB_DIR}/SparkEngineLib.lib"
    spark_sodium angelscript zstd tinyobjloader stb_image
    cgltf miniaudio tinyexr miniz Jolt Recast Detour glad dxgi d3d11 d3d12 d3dcompiler dxguid dxcompiler
    bcrypt winmm dbghelp xaudio2_8 ws2_32 wsock32 crypt32 wldap32 normaliz legacy_stdio_definitions opengl32)

# Refresh the runtime shader directory on every build, including shader-only edits.
file(GLOB shaders CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.hlsl" "${CMAKE_CURRENT_SOURCE_DIR}/*.hlsli")
if(shaders)
    add_custom_target(AvalancheShaders
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:Avalanche>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${shaders} "${CMAKE_CURRENT_SOURCE_DIR}/Frost.sparkenv" "$<TARGET_FILE_DIR:Avalanche>"
        VERBATIM)
    add_dependencies(Avalanche AvalancheShaders)
endif()

find_file(DXC_RUNTIME dxcompiler.dll HINTS "$ENV{WindowsSdkDir}/bin/$ENV{WindowsSDKVersion}/x64"
          NO_DEFAULT_PATH REQUIRED)
get_filename_component(DXC_DIR "${DXC_RUNTIME}" DIRECTORY)
add_custom_command(TARGET Avalanche POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${DXC_RUNTIME}" "${DXC_DIR}/dxil.dll" "$<TARGET_FILE_DIR:Avalanche>" VERBATIM)
