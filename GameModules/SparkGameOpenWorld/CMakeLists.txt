cmake_minimum_required(VERSION 3.25)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(SparkGameOpenWorld LANGUAGES CXX)
    find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)
else()
    set(SPARK_ENGINE_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/SparkSDK/Include")
    if(NOT COMMAND spark_add_game_module)
        include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/SparkGameModule.cmake")
    endif()
endif()

file(GLOB_RECURSE SPARK_GAME_OW_SOURCES CONFIGURE_DEPENDS
    "Source/*.cpp" "Source/*.h" "Source/*.hpp")
spark_add_game_module(SparkGameOpenWorld ${SPARK_GAME_OW_SOURCES})
target_include_directories(SparkGameOpenWorld PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source")

get_target_property(_ow_includes SparkGameOpenWorld INCLUDE_DIRECTORIES)
foreach(_inc IN LISTS _ow_includes)
    if(_inc MATCHES "(^|/)(SparkEngine/Source|include/SparkEngine|ThirdParty)(/|$)")
        message(FATAL_ERROR "SparkGameOpenWorld must use only the public SDK. Private include path: ${_inc}")
    endif()
endforeach()

spark_stage_game_module_content(SparkGameOpenWorld DIRECTORIES Shaders Assets)
if(TARGET SparkRuntimeShaders)
    add_dependencies(SparkGameOpenWorld SparkRuntimeShaders)
endif()

if(MSVC)
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/Source" PREFIX "Source Files" FILES ${SPARK_GAME_OW_SOURCES})
    set_property(TARGET SparkGameOpenWorld PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
