# Build the ten standalone consumers against one minimal installation.
# Uses the same SPARK_* build, source, test and generator inputs as RunInstalledSDKTemplate.cmake.
cmake_minimum_required(VERSION 3.25)

foreach(_required IN ITEMS SPARK_ENGINE_BUILD_DIR SPARK_SOURCE_ROOT SPARK_CONFIG SPARK_TEST_ROOT
                           SPARK_CONSUMER_GENERATOR)
    if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
        message(FATAL_ERROR "${_required} is required for the installed all-templates test")
    endif()
endforeach()
foreach(_path IN ITEMS SPARK_ENGINE_BUILD_DIR SPARK_SOURCE_ROOT SPARK_TEST_ROOT)
    file(TO_CMAKE_PATH "${${_path}}" ${_path})
endforeach()
if(NOT EXISTS "${SPARK_ENGINE_BUILD_DIR}/CMakeCache.txt")
    message(FATAL_ERROR "No configured engine build at ${SPARK_ENGINE_BUILD_DIR}")
endif()

function(_run_checked _stage)
    execute_process(
        COMMAND ${ARGN}
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _output
        ERROR_VARIABLE _error
        TIMEOUT 1500)
    if(NOT "${_result}" STREQUAL "0")
        message(FATAL_ERROR "${_stage} failed (${_result}):\n${_output}\n${_error}")
    endif()
endfunction()

set(_templates Blank3D Cinematic EmptyProject FPSStarter MMOStarter MultiplayerArena
               PlatformerKit RPGStarter ThirdPersonStarter TopDownStarter)

# Keep a missing SDK consumer visible even if its entire package was removed.
# Also fail when a new package has not been added to the isolated build matrix.
file(GLOB _candidates LIST_DIRECTORIES TRUE "${SPARK_SOURCE_ROOT}/Templates/*")
set(_available "")
foreach(_candidate IN LISTS _candidates)
    if(IS_DIRECTORY "${_candidate}" AND EXISTS "${_candidate}/CMakeLists.txt")
        get_filename_component(_name "${_candidate}" NAME)
        list(APPEND _available "${_name}")
    endif()
endforeach()
list(SORT _available)
if(NOT _available STREQUAL _templates)
    message(FATAL_ERROR
        "Standalone template inventory differs from the SDK smoke matrix\n"
        "available: ${_available}\n"
        "expected: ${_templates}")
endif()

# Keep the caller's test root intact. Only this runner's staging tree may be cleared.
file(MAKE_DIRECTORY "${SPARK_TEST_ROOT}")
file(REAL_PATH "${SPARK_TEST_ROOT}" _root)
set(_stage "${_root}/all-sdk-templates")
if(IS_SYMLINK "${_stage}")
    message(FATAL_ERROR "Refusing to clear a linked staging tree: ${_stage}")
endif()
file(REMOVE_RECURSE "${_stage}")
if(EXISTS "${_stage}")
    message(FATAL_ERROR "Could not clear previous template artifacts in ${_stage}")
endif()
set(INSTALL_PREFIX "${_stage}/prefix")
foreach(_component IN ITEMS runtime game-sdk)
    _run_checked("Install the ${_component} component"
        "${CMAKE_COMMAND}" --install "${SPARK_ENGINE_BUILD_DIR}"
        --config "${SPARK_CONFIG}" --prefix "${INSTALL_PREFIX}" --component "${_component}")
endforeach()
if(EXISTS "${INSTALL_PREFIX}/include/SparkEngine")
    message(FATAL_ERROR "Private engine headers leaked into the minimal SDK at ${INSTALL_PREFIX}/include/SparkEngine")
endif()
set(_package "${INSTALL_PREFIX}/lib/cmake/SparkEngine")
if(NOT EXISTS "${_package}/SparkEngineConfig.cmake" OR NOT EXISTS "${INSTALL_PREFIX}/include/Spark/SparkSDK.h")
    message(FATAL_ERROR "Incomplete game-sdk installation in ${INSTALL_PREFIX}")
endif()

set(_options -G "${SPARK_CONSUMER_GENERATOR}"
    "-DSparkEngine_DIR=${_package}"
    "-DCMAKE_BUILD_TYPE=${SPARK_CONFIG}"
    "-DCMAKE_CONFIGURATION_TYPES=${SPARK_CONFIG}"
    "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"
    "-DCMAKE_CXX_COMPILER_LAUNCHER=")
if(SPARK_CONSUMER_MAKE_PROGRAM)
    list(APPEND _options "-DCMAKE_MAKE_PROGRAM=${SPARK_CONSUMER_MAKE_PROGRAM}")
endif()
if(SPARK_CONSUMER_PLATFORM)
    list(APPEND _options -A "${SPARK_CONSUMER_PLATFORM}")
endif()
if(SPARK_CONSUMER_TOOLSET)
    list(APPEND _options -T "${SPARK_CONSUMER_TOOLSET}")
endif()
if(SPARK_CONSUMER_COMPILER)
    list(APPEND _options "-DCMAKE_CXX_COMPILER=${SPARK_CONSUMER_COMPILER}")
endif()
if(SPARK_CONSUMER_TOOLCHAIN)
    list(APPEND _options "-DCMAKE_TOOLCHAIN_FILE=${SPARK_CONSUMER_TOOLCHAIN}")
endif()

foreach(_name IN LISTS _templates)
    # game-sdk ships headers and helpers. Copy the consumer separately so relative
    # includes cannot silently reach back into the engine checkout.
    set(_template "${SPARK_SOURCE_ROOT}/Templates/${_name}")
    set(_source "${_stage}/src/${_name}")
    set(_build "${_stage}/b/${_name}")
    file(COPY "${_template}/CMakeLists.txt" "${_template}/Source" DESTINATION "${_source}")
    _run_checked("Configure ${_name} against game-sdk"
        "${CMAKE_COMMAND}" -S "${_source}" -B "${_build}" ${_options})

    file(STRINGS "${_build}/CMakeCache.txt" _resolved REGEX "^SparkEngine_DIR:[^=]+=")
    string(REGEX REPLACE "^SparkEngine_DIR:[^=]+=" "" _resolved "${_resolved}")
    if(NOT _resolved OR NOT "${_resolved}" PATH_EQUAL "${_package}")
        message(FATAL_ERROR "${_name} did not resolve the staged package: ${_resolved}")
    endif()
    _run_checked("Build ${_name} against game-sdk"
        "${CMAKE_COMMAND}" --build "${_build}" --config "${SPARK_CONFIG}" --parallel 2)

    file(GLOB_RECURSE _images LIST_DIRECTORIES FALSE
        "${_build}/${_name}.dll" "${_build}/lib${_name}.dll"
        "${_build}/lib${_name}.so" "${_build}/lib${_name}.dylib")
    list(FILTER _images EXCLUDE REGEX "/CMakeFiles/")
    list(LENGTH _images _count)
    if(NOT _count EQUAL 1)
        message(FATAL_ERROR "Expected one ${_name} shared library under ${_build}, found ${_count}: ${_images}")
    endif()
    file(SIZE "${_images}" _bytes)
    if(_bytes LESS 1)
        message(FATAL_ERROR "Empty module image: ${_images}")
    endif()
    if(NOT EXISTS "${_images}.sparkabi")
        message(FATAL_ERROR "Missing pre-load sidecar for ${_images}")
    endif()
    file(READ "${_images}.sparkabi" _sidecar)
    file(SHA256 "${_images}" _hash)
    if(NOT _sidecar MATCHES "binary_sha256=${_hash}([\r\n]|$)")
        message(FATAL_ERROR "Pre-load sidecar does not identify ${_images}")
    endif()
    message(STATUS "SPARK_SDK_TEMPLATE module=${_name} bytes=${_bytes} sha256=${_hash}")
endforeach()
