cmake_minimum_required(VERSION 3.25)

# ================================================================
# SparkGamePlatformer - 3D Platformer Game Module DLL
#
# Showcases SparkEngine's 3D platformer mechanics:
#   - Physics-based player movement with state machine
#   - Coyote time, jump buffering, variable jump height
#   - Moving/falling/bouncy/disappearing platforms
#   - Collectibles with magnet power-up
#   - Hazards with invincibility frames
#   - Checkpoint/respawn system
#   - Third-person follow camera with collision
#
# Built as a pure public-SDK shared library loaded by the engine at
# runtime via SparkEngine::SparkPublicSDK (COMPONENTS GameModules).
# ================================================================

if(NOT CMAKE_PROJECT_NAME OR CMAKE_PROJECT_NAME STREQUAL "SparkGamePlatformer")
    project(SparkGamePlatformer LANGUAGES CXX)
    set(SPARK_GAME_PLATFORMER_STANDALONE TRUE)
else()
    set(SPARK_GAME_PLATFORMER_STANDALONE FALSE)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------
# Collect SparkGamePlatformer source files
# ---------------------------------------------------------------------
file(GLOB_RECURSE SPARK_GAME_PLATFORMER_SOURCES
    CONFIGURE_DEPENDS
    "Source/*.cpp"
    "Source/*.h"
    "Source/*.hpp"
)
if(COMMAND spark_exclude_sources_matching)
    spark_exclude_sources_matching(SPARK_GAME_PLATFORMER_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}" ".*[Tt]est.*")
    spark_exclude_sources_matching(SPARK_GAME_PLATFORMER_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}" ".*[Ee]xample.*")
else()
    list(FILTER SPARK_GAME_PLATFORMER_SOURCES EXCLUDE REGEX "/Source/.*[Tt]est")
    list(FILTER SPARK_GAME_PLATFORMER_SOURCES EXCLUDE REGEX "/Source/.*[Ee]xample")
endif()

# ---------------------------------------------------------------------
# Standalone installed-SDK build (no engine source checkout required)
# ---------------------------------------------------------------------
if(SPARK_GAME_PLATFORMER_STANDALONE AND (DEFINED SparkEngine_DIR OR NOT SPARK_ENGINE_DIR))
    find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)
    spark_add_game_module(SparkGamePlatformer ${SPARK_GAME_PLATFORMER_SOURCES})
    target_include_directories(SparkGamePlatformer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source")
    return()
endif()

# ---------------------------------------------------------------------
# In-tree and -DSPARK_ENGINE_DIR pure-SDK build path
# ---------------------------------------------------------------------
if(SPARK_GAME_PLATFORMER_STANDALONE)
    message(STATUS "SparkGamePlatformer standalone build - Engine at: ${SPARK_ENGINE_DIR}")

    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

    foreach(config Debug Release RelWithDebInfo MinSizeRel)
        string(TOUPPER ${config} CONFIG_UPPER)
        set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CONFIG_UPPER} ${CMAKE_BINARY_DIR}/bin)
        set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${CONFIG_UPPER} ${CMAKE_BINARY_DIR}/bin)
        set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${CONFIG_UPPER} ${CMAKE_BINARY_DIR}/lib)
    endforeach()

    if(MSVC)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        add_compile_options(/W3 /MP /bigobj /wd4005 /wd4996 /wd4244 /wd4267)
        add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS SPARK_PLATFORM_WINDOWS)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(-Wall -Wextra -Wno-unused-parameter -fPIC)
    endif()

    set(SPARK_ENGINE_INCLUDE_DIR "${SPARK_ENGINE_DIR}/SparkSDK/Include")
    if(NOT TARGET Spark::SparkPublicSDK AND NOT TARGET SparkPublicSDK)
        add_library(SparkPublicSDK INTERFACE)
        target_include_directories(SparkPublicSDK INTERFACE "${SPARK_ENGINE_INCLUDE_DIR}")
        target_compile_features(SparkPublicSDK INTERFACE cxx_std_23)
        if(APPLE)
            target_link_options(SparkPublicSDK INTERFACE "LINKER:-undefined,dynamic_lookup")
        endif()
    endif()
else()
    set(SPARK_ENGINE_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/SparkSDK/Include")
endif()

if(NOT COMMAND spark_add_game_module)
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/SparkGameModule.cmake")
endif()

spark_add_game_module(SparkGamePlatformer ${SPARK_GAME_PLATFORMER_SOURCES})
target_include_directories(SparkGamePlatformer PRIVATE "Source")

if(WIN32)
    target_compile_definitions(SparkGamePlatformer PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS SPARK_PLATFORM_WINDOWS
    )
elseif(APPLE)
    target_compile_definitions(SparkGamePlatformer PRIVATE SPARK_PLATFORM_MACOS)
else()
    target_compile_definitions(SparkGamePlatformer PRIVATE SPARK_PLATFORM_LINUX)
endif()

# Negative boundary guard: ensure SparkGamePlatformer never inherits private engine headers.
get_target_property(_platformer_target_includes SparkGamePlatformer INCLUDE_DIRECTORIES)
foreach(_inc IN LISTS _platformer_target_includes)
    if(_inc MATCHES "SparkEngine/Source" OR _inc MATCHES "include/SparkEngine")
        message(FATAL_ERROR
            "SparkGamePlatformer must link only the public SDK; private engine include path leaked: ${_inc}")
    endif()
endforeach()

# ---------------------------------------------------------------------
# Post-build: runtime content, staged where the engine executable runs
# ---------------------------------------------------------------------
spark_stage_game_module_content(SparkGamePlatformer DIRECTORIES Shaders Assets)

# Copy shaders from engine. In-tree builds stage them once through the shared
# SparkRuntimeShaders target: every module copying the same files into the
# same bin/<config>/Shaders directory raced under parallel MSBuild builds.
if(TARGET SparkRuntimeShaders AND NOT SPARK_GAME_PLATFORMER_STANDALONE)
    add_dependencies(SparkGamePlatformer SparkRuntimeShaders)
else()
    if(SPARK_GAME_PLATFORMER_STANDALONE)
        set(SHADER_SOURCE_DIR "${SPARK_ENGINE_DIR}/SparkEngine/Shaders/HLSL")
    else()
        set(SHADER_SOURCE_DIR "${CMAKE_SOURCE_DIR}/SparkEngine/Shaders/HLSL")
    endif()
    if(EXISTS "${SHADER_SOURCE_DIR}")
        file(GLOB_RECURSE SHADER_FILES "${SHADER_SOURCE_DIR}/*.hlsl")
        spark_stage_game_module_content(SparkGamePlatformer COPY_FILES Shaders ${SHADER_FILES})
    endif()
endif()

# ---------------------------------------------------------------------
# Visual Studio settings
# ---------------------------------------------------------------------
if(MSVC)
    foreach(src ${SPARK_GAME_PLATFORMER_SOURCES})
        get_filename_component(dir "${src}" DIRECTORY)
        file(RELATIVE_PATH grp "${CMAKE_CURRENT_SOURCE_DIR}/Source" "${dir}")
        string(REPLACE "/" "\\\\" grp "${grp}")
        if(grp STREQUAL "")
            source_group("Source Files" FILES "${src}")
        else()
            source_group("Source Files\\\\${grp}" FILES "${src}")
        endif()
    endforeach()

    if(SPARK_GAME_PLATFORMER_STANDALONE)
        set_property(TARGET SparkGamePlatformer PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${SPARK_ENGINE_DIR}")
    else()
        set_property(TARGET SparkGamePlatformer PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    endif()
endif()

message(STATUS "SparkGamePlatformer configured as SHARED LIBRARY (pure public-SDK platformer game module DLL)")
if(SPARK_GAME_PLATFORMER_STANDALONE)
    message(STATUS "  Mode: Standalone build")
    message(STATUS "  Engine: ${SPARK_ENGINE_DIR}")
else()
    message(STATUS "  Mode: Sub-project of SparkEngine")
endif()
