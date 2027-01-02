cmake_minimum_required(VERSION 3.25)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(SparkGameRTS LANGUAGES CXX)
    find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)
else()
    set(SPARK_ENGINE_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/SparkSDK/Include")
    if(NOT COMMAND spark_add_game_module)
        include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/SparkGameModule.cmake")
    endif()
endif()

file(GLOB_RECURSE SPARK_GAME_RTS_SOURCES CONFIGURE_DEPENDS
    "Source/*.cpp" "Source/*.h" "Source/*.hpp")
spark_add_game_module(SparkGameRTS ${SPARK_GAME_RTS_SOURCES})
target_include_directories(SparkGameRTS PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source")

# Keep the fixed-step simulation deterministic across platforms.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(SparkGameRTS PRIVATE -ffp-contract=off)
endif()

get_target_property(_rts_includes SparkGameRTS INCLUDE_DIRECTORIES)
foreach(_inc IN LISTS _rts_includes)
    if(_inc MATCHES "(^|/)(SparkEngine/Source|include/SparkEngine|ThirdParty)(/|$)")
        message(FATAL_ERROR "SparkGameRTS must use only the public SDK. Private include path: ${_inc}")
    endif()
endforeach()

spark_stage_game_module_content(SparkGameRTS DIRECTORIES Shaders Assets)
if(TARGET SparkRuntimeShaders)
    add_dependencies(SparkGameRTS SparkRuntimeShaders)
endif()

if(MSVC)
    source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/Source" PREFIX "Source Files" FILES ${SPARK_GAME_RTS_SOURCES})
    set_property(TARGET SparkGameRTS PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
