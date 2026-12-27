cmake_minimum_required(VERSION 3.25)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)

project(ThirdPersonStarter LANGUAGES CXX)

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

spark_add_game_module(ThirdPersonStarter ${GAME_SOURCES})
target_include_directories(ThirdPersonStarter PRIVATE "Source")
if(WIN32)
    target_include_directories(ThirdPersonStarter SYSTEM PRIVATE
        "${SPARK_ENGINE_INCLUDE_DIR}/SparkEngine"
        "${SPARK_ENGINE_INCLUDE_DIR}/SparkEngine/ThirdParty")
endif()
