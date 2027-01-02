cmake_minimum_required(VERSION 3.25)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(SparkGameVisualScript LANGUAGES CXX)
    find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)
else()
    set(SPARK_ENGINE_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/SparkSDK/Include")
    if(NOT COMMAND spark_add_game_module)
        include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/SparkGameModule.cmake")
    endif()
endif()

file(GLOB_RECURSE SPARK_GAME_SOURCES CONFIGURE_DEPENDS "Source/*.cpp" "Source/*.h" "Source/*.hpp")
spark_add_game_module(SparkGameVisualScript ${SPARK_GAME_SOURCES})
target_include_directories(SparkGameVisualScript PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source")

get_target_property(_module_includes SparkGameVisualScript INCLUDE_DIRECTORIES)
foreach(_inc IN LISTS _module_includes)
    string(REPLACE "\\" "/" _inc "${_inc}")
    if(_inc MATCHES "(^|/)(SparkEngine/Source|include/SparkEngine|ThirdParty)(/|$)")
        message(FATAL_ERROR "SparkGameVisualScript must use only the public SDK. Private include path: ${_inc}")
    endif()
endforeach()

# Generated scripts and their sound cues are required beside the executable.
spark_stage_game_module_content(SparkGameVisualScript
    DIRECTORIES Assets Shaders
    COPY_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}/Assets" Assets)
if(TARGET SparkRuntimeShaders)
    add_dependencies(SparkGameVisualScript SparkRuntimeShaders)
endif()

if(MSVC)
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/Source" PREFIX "Source Files" FILES ${SPARK_GAME_SOURCES})
    set_property(TARGET SparkGameVisualScript PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
