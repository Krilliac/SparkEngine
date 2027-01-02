cmake_minimum_required(VERSION 3.25)
if(NOT DEFINED SPARK_ENGINE_VERSION OR SPARK_ENGINE_VERSION STREQUAL "")
    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/SparkWindowsVersionInfo.cmake")
    spark_resolve_engine_version(SPARK_ENGINE_VERSION)
endif()
project(SparkAutomation VERSION ${SPARK_ENGINE_VERSION} LANGUAGES CXX)
add_executable(SparkAutomation src/main.cpp)
target_compile_definitions(SparkAutomation PRIVATE
    SPARK_AUTOMATION_VERSION=\"${PROJECT_VERSION}\"
)
target_compile_features(SparkAutomation PRIVATE cxx_std_23)
if(MSVC)
    target_compile_definitions(SparkAutomation PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(SparkAutomation PRIVATE /W4 /permissive-)
else()
    target_compile_options(SparkAutomation PRIVATE -Wall -Wextra -Wpedantic)
    if(MINGW)
        target_link_options(SparkAutomation PRIVATE -municode)
    endif()
endif()
if(APPLE)
    target_link_libraries(SparkAutomation PRIVATE proc)
endif()
set_target_properties(SparkAutomation PROPERTIES FOLDER "Tools")
install(TARGETS SparkAutomation RUNTIME DESTINATION bin COMPONENT tools)

if(BUILD_TESTS)
    enable_testing()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME SparkAutomationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_automation.py"
                "$<TARGET_FILE:SparkAutomation>")
    set_tests_properties(SparkAutomationContract PROPERTIES
        TIMEOUT 90
        LABELS "automation;cli;integration;process")
endif()
