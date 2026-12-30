cmake_minimum_required(VERSION 3.25)

# ================================================================
# SparkGameFPS - Game Module DLL
#
# SparkGameFPS compiles as a shared library (DLL on Windows, .so on Linux)
# that the SparkEngine executable loads at runtime via ModuleManager.
#
# This CMakeLists.txt can be used in three ways:
#   1. As a subdirectory of the main SparkEngine build (typical dev workflow)
#   2. Standalone with the installed SDK (no engine source checkout)
#      cmake -B build -DCMAKE_PREFIX_PATH=<installed-sdk-prefix>
#   3. Standalone with an engine source tree
#      cmake -B build -DSPARK_ENGINE_DIR=<path-to-engine>
#
# Similar to how Unreal Engine game projects generate their own solution
# files and compile game code into modules that the engine loads.
# ================================================================

# When built standalone, this is the top-level project
if(NOT CMAKE_PROJECT_NAME OR CMAKE_PROJECT_NAME STREQUAL "SparkGameFPS")
    project(SparkGameFPS LANGUAGES CXX)
    set(SPARK_GAME_FPS_STANDALONE TRUE)
else()
    set(SPARK_GAME_FPS_STANDALONE FALSE)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(SPARK_GAME_FPS_STANDALONE AND (DEFINED SparkEngine_DIR OR NOT SPARK_ENGINE_DIR))
    find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)
    include(cmake/InstalledFPS.cmake)
    spark_add_installed_fps()
    return()
endif()

# ---------------------------------------------------------------------
# Unified pure-SDK build path (in-tree and -DSPARK_ENGINE_DIR standalone)
#
# Both modes compile all FPS sources strictly through spark_add_installed_fps()
# against the isolated SparkSDK/Include headers and link via
# spark_add_game_module() (Spark::SparkRuntime on Windows, Spark::SparkPublicSDK
# on POSIX) with zero SparkEngine/Source or private third-party linkage.
# ---------------------------------------------------------------------
if(SPARK_GAME_FPS_STANDALONE)
    if(NOT SPARK_ENGINE_DIR)
        set(SPARK_ENGINE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH
            "Path to SparkEngine root directory")
    endif()

    message(STATUS "SparkGameFPS standalone build - Engine at: ${SPARK_ENGINE_DIR}")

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
    set(SPARK_ENGINE_LIBRARIES SparkPublicSDK)
else()
    set(SPARK_ENGINE_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/SparkSDK/Include")
    if(WIN32)
        set(SPARK_ENGINE_LIBRARIES SparkRuntime)
    else()
        set(SPARK_ENGINE_LIBRARIES SparkPublicSDK)
    endif()
endif()

if(NOT COMMAND spark_add_game_module)
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/SparkGameModule.cmake")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/cmake/InstalledFPS.cmake")
spark_add_installed_fps(OBJECTS_ONLY)

# Top-level module target declaration so build-matrix inventory sees SparkGameFPS
# as a concrete shared_library target while object compilation remains isolated in
# SparkGameFPSObjects (public SDK headers only).
spark_add_game_module(SparkGameFPS $<TARGET_OBJECTS:SparkGameFPSObjects>)

# Negative boundary guard: ensure SparkGameFPS never inherits SparkEngine/Source.
get_target_property(_fps_target_includes SparkGameFPS INCLUDE_DIRECTORIES)
foreach(_inc IN LISTS _fps_target_includes)
    if(_inc MATCHES "SparkEngine/Source" OR _inc MATCHES "include/SparkEngine")
        message(FATAL_ERROR
            "SparkGameFPS must link only the public SDK; private engine include path leaked: ${_inc}")
    endif()
endforeach()

# Collect sources for IDE source_group organization only (compilation uses SparkGameFPSObjects).
file(GLOB_RECURSE SPARK_GAME_FPS_SOURCES
    CONFIGURE_DEPENDS
    "Source/*.cpp"
    "Source/*.h"
    "Source/*.hpp"
)

# ---------------------------------------------------------------------
# Post-build: Copy the game DLL next to the engine executable
# ---------------------------------------------------------------------
# NOTE: The copy of SparkGameFPS.dll to the engine output directory is handled
# by a post-build step on SparkEngine (in root CMakeLists.txt) to avoid a
# circular build dependency between SparkEngine and SparkGameFPS.

# ---------------------------------------------------------------------
# Asset Management
# ---------------------------------------------------------------------
spark_stage_game_module_content(SparkGameFPS DIRECTORIES Shaders Assets)

# In-tree builds use SparkRuntimeContent. Standalone builds stage their own assets.
set(ASSET_ROOT "${CMAKE_SOURCE_DIR}")
if(SPARK_GAME_FPS_STANDALONE)
    set(ASSET_ROOT "${SPARK_ENGINE_DIR}")
endif()

if(SPARK_GAME_FPS_STANDALONE AND EXISTS "${ASSET_ROOT}/Assets/Models")
    spark_stage_game_module_content(SparkGameFPS COPY_DIRECTORIES "${ASSET_ROOT}/Assets/Models" Assets/Models)
endif()

if(SPARK_GAME_FPS_STANDALONE AND EXISTS "${ASSET_ROOT}/Assets/Scenes")
    spark_stage_game_module_content(SparkGameFPS COPY_DIRECTORIES "${ASSET_ROOT}/Assets/Scenes" Assets/Scenes)
endif()

# Copy shaders from engine. In-tree builds stage them once through the shared
# SparkRuntimeShaders target: every module copying the same files into the
# same bin/<config>/Shaders directory raced under parallel MSBuild builds.
if(TARGET SparkRuntimeShaders AND NOT SPARK_GAME_FPS_STANDALONE)
    add_dependencies(SparkGameFPS SparkRuntimeShaders)
else()
    set(SHADER_SOURCE_DIR "${ENGINE_SOURCE_DIR}/../Shaders/HLSL")
    if(NOT EXISTS "${SHADER_SOURCE_DIR}")
        set(SHADER_SOURCE_DIR "${ASSET_ROOT}/SparkEngine/Shaders/HLSL")
    endif()
    if(EXISTS "${SHADER_SOURCE_DIR}")
        file(GLOB_RECURSE SHADER_FILES "${SHADER_SOURCE_DIR}/*.hlsl")
        spark_stage_game_module_content(SparkGameFPS COPY_FILES Shaders ${SHADER_FILES})
    endif()
endif()

# Ensure SparkConsole is copied if available
if(TARGET SparkConsole)
    add_dependencies(SparkGameFPS SparkConsole)
    add_custom_command(TARGET SparkGameFPS POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SparkConsole>
            $<TARGET_FILE_DIR:SparkGameFPS>
        COMMENT "Copying SparkConsole to output directory"
        VERBATIM
    )
endif()

# ---------------------------------------------------------------------
# Visual Studio settings
# ---------------------------------------------------------------------
if(MSVC)
    foreach(src ${SPARK_GAME_FPS_SOURCES})
        get_filename_component(dir "${src}" DIRECTORY)
        file(RELATIVE_PATH grp "${CMAKE_CURRENT_SOURCE_DIR}/Source" "${dir}")
        string(REPLACE "/" "\\\\" grp "${grp}")
        if(grp STREQUAL "")
            source_group("Source Files" FILES "${src}")
        else()
            source_group("Source Files\\\\${grp}" FILES "${src}")
        endif()
    endforeach()

    if(SPARK_GAME_FPS_STANDALONE)
        set_property(TARGET SparkGameFPS PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${SPARK_ENGINE_DIR}")
    else()
        set_property(TARGET SparkGameFPS PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    endif()

    # Exclude shader files from compilation
    file(GLOB_RECURSE ALL_SHADER_FILES "*.hlsl")
    if(ALL_SHADER_FILES)
        set_source_files_properties(${ALL_SHADER_FILES} PROPERTIES
            VS_TOOL_OVERRIDE "None"
        )
    endif()
endif()

message(STATUS "SparkGameFPS configured as SHARED LIBRARY (game module DLL)")
if(SPARK_GAME_FPS_STANDALONE)
    message(STATUS "  Mode: Standalone build")
    message(STATUS "  Engine: ${SPARK_ENGINE_DIR}")
else()
    message(STATUS "  Mode: Sub-project of SparkEngine")
endif()
