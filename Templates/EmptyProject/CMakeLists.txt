cmake_minimum_required(VERSION 3.25)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)

project(EmptyProject LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    find_package(SparkEngine CONFIG REQUIRED COMPONENTS GameModules)
else()
    find_package(SparkEngine CONFIG REQUIRED)
endif()

set(GAME_SOURCES
    Source/GameModule.cpp
    Source/GameModule.h
)

spark_add_game_module(EmptyProject ${GAME_SOURCES})
target_include_directories(EmptyProject PRIVATE "Source")
if(WIN32)
    # The scene-backed template ships with the full development SDK. Its
    # header-only bridge needs installed ECS definitions as well as Spark/.
    target_include_directories(EmptyProject SYSTEM PRIVATE
        "${SPARK_ENGINE_INCLUDE_DIR}/SparkEngine"
        "${SPARK_ENGINE_INCLUDE_DIR}/SparkEngine/ThirdParty")
endif()
