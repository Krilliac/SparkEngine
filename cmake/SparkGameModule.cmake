#[=============================================================================[
  SparkGameModule.cmake - Helper function for creating game module DLLs

  Usage in a standalone game project:

    find_package(SparkEngine REQUIRED)

    file(GLOB_RECURSE GAME_SOURCES "Source/*.cpp" "Source/*.h")
    spark_add_game_module(MyGame ${GAME_SOURCES})

  This creates a SHARED library with the correct definitions. Windows modules
  link the static engine SDK; POSIX modules use the header/interface target and
  resolve engine symbols from the exporting host at load time.
#]=============================================================================]

include_guard(GLOBAL)

set(_SPARK_MODULE_ABI_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}")

# Keep the pre-load sidecar in lockstep with the SDK header.  A numeric
# fallback here is unsafe: changing IModule can otherwise leave every module
# advertising the previous ABI until somebody manually reconfigures CMake.
set(_spark_sdk_version_header "")
if(DEFINED SPARK_ENGINE_INCLUDE_DIR)
    # The package config sets this to its installed include root. Do not fall
    # back to the consumer's source tree: a local/stale SparkSDK header must
    # not make an incomplete installed package configure successfully.
    set(_spark_sdk_version_candidates
        "${SPARK_ENGINE_INCLUDE_DIR}/Spark/Version.h")
else()
    set(_spark_sdk_version_candidates
        "${CMAKE_SOURCE_DIR}/SparkSDK/Include/Spark/Version.h"
        "${_SPARK_MODULE_ABI_CMAKE_DIR}/../SparkSDK/Include/Spark/Version.h")
endif()
foreach(_candidate IN LISTS _spark_sdk_version_candidates)
    if(EXISTS "${_candidate}")
        set(_spark_sdk_version_header "${_candidate}")
        break()
    endif()
endforeach()
if(NOT _spark_sdk_version_header)
    message(FATAL_ERROR
        "SparkGameModule: could not locate Spark/Version.h to determine the module SDK ABI")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_spark_sdk_version_header}")

# Reads `#define NAME <integer>` (decimal or 0x hex, optional u suffix) from
# HEADER as a decimal string; the header must define NAME exactly once.
function(_spark_read_sdk_define HEADER NAME OUTPUT_VARIABLE)
    file(STRINGS "${HEADER}" _lines
        REGEX "^#[ \t]*define[ \t]+${NAME}[ \t]+(0[xX][0-9A-Fa-f]+|[0-9]+)[uU]?([ \t]|$)")
    list(LENGTH _lines _count)
    file(STRINGS "${HEADER}" _all_definitions REGEX "^#[ \t]*define[ \t]+${NAME}([ \t]|$)")
    list(LENGTH _all_definitions _all_count)
    if(NOT _count EQUAL 1 OR NOT _all_count EQUAL 1 OR
       NOT _lines MATCHES "${NAME}[ \t]+(0[xX][0-9A-Fa-f]+|[0-9]+)")
        message(FATAL_ERROR
            "SparkGameModule: ${HEADER} must contain exactly one ${NAME} definition")
    endif()
    math(EXPR _value "${CMAKE_MATCH_1}" OUTPUT_FORMAT DECIMAL)
    set(${OUTPUT_VARIABLE} "${_value}" PARENT_SCOPE)
endfunction()

_spark_read_sdk_define("${_spark_sdk_version_header}" SPARK_SDK_VERSION _spark_sdk_version)
set_property(GLOBAL PROPERTY SPARK_MODULE_CURRENT_SDK_VERSION "${_spark_sdk_version}")

# The descriptor format, size, magic and runtime ABI version live next to it in
# Spark/ModuleABI.h. Deriving them here (rather than passing literals to the
# sidecar writer) keeps a header bump from leaving every new module advertising
# the previous descriptor and being rejected before load.
get_filename_component(_spark_sdk_header_dir "${_spark_sdk_version_header}" DIRECTORY)
set(_spark_module_abi_header "${_spark_sdk_header_dir}/ModuleABI.h")
if(NOT EXISTS "${_spark_module_abi_header}")
    message(FATAL_ERROR
        "SparkGameModule: could not locate ${_spark_module_abi_header} to determine the module "
        "compatibility descriptor")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_spark_module_abi_header}")

foreach(_spark_abi_field IN ITEMS DESCRIPTOR_VERSION DESCRIPTOR_SIZE MAGIC)
    _spark_read_sdk_define("${_spark_module_abi_header}" SPARK_MODULE_ABI_${_spark_abi_field} _spark_abi_value)
    set_property(GLOBAL PROPERTY SPARK_MODULE_ABI_${_spark_abi_field} "${_spark_abi_value}")
endforeach()
_spark_read_sdk_define("${_spark_module_abi_header}" SPARK_MODULE_RUNTIME_ABI_VERSION _spark_abi_value)
set_property(GLOBAL PROPERTY SPARK_MODULE_RUNTIME_ABI_VERSION "${_spark_abi_value}")

# WriteSparkModuleABI.cmake stamps the FourCC itself; refuse to emit sidecars
# the host would reject with "bad magic" if the header's value ever moves.
get_property(_spark_abi_magic GLOBAL PROPERTY SPARK_MODULE_ABI_MAGIC)
if(NOT _spark_abi_magic EQUAL 1263685715)
    message(FATAL_ERROR
        "SparkGameModule: SPARK_MODULE_ABI_MAGIC in ${_spark_module_abi_header} is ${_spark_abi_magic}, but "
        "WriteSparkModuleABI.cmake writes magic=1263685715; update both together")
endif()

function(_spark_detect_cxx_language_abi OUTPUT_VARIABLE)
    if(DEFINED SPARK_MODULE_CXX_LANGUAGE_ABI)
        set(${OUTPUT_VARIABLE} "${SPARK_MODULE_CXX_LANGUAGE_ABI}" PARENT_SCOPE)
        return()
    endif()

    if(CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR
            "spark_configure_module_abi: cross-compiling requires SPARK_MODULE_CXX_LANGUAGE_ABI "
            "to be set to the target compiler's _MSVC_LANG or __cplusplus value")
    endif()

    set(_probe_source "${CMAKE_BINARY_DIR}/CMakeFiles/SparkModuleCxxLanguageProbe.cpp")
    file(WRITE "${_probe_source}" [=[
#include <cstdio>
int main()
{
#if defined(_MSC_VER)
    std::printf("%ld", static_cast<long>(_MSVC_LANG));
#else
    std::printf("%ld", static_cast<long>(__cplusplus));
#endif
    return 0;
}
]=])
    try_run(_probe_run_result _probe_compile_result
        SOURCES "${_probe_source}"
        CMAKE_FLAGS
            "-DCMAKE_CXX_STANDARD=23"
            "-DCMAKE_CXX_STANDARD_REQUIRED=ON"
            "-DCMAKE_CXX_EXTENSIONS=OFF"
        RUN_OUTPUT_VARIABLE _probe_output)
    string(STRIP "${_probe_output}" _probe_output)
    if(NOT _probe_compile_result OR NOT _probe_run_result EQUAL 0 OR
       NOT _probe_output MATCHES "^[0-9]+$")
        message(FATAL_ERROR
            "spark_configure_module_abi: failed to detect the compiler's C++ language ABI value")
    endif()

    set(SPARK_MODULE_CXX_LANGUAGE_ABI "${_probe_output}" CACHE INTERNAL
        "Exact _MSVC_LANG/__cplusplus value for Spark module compatibility")
    set(${OUTPUT_VARIABLE} "${_probe_output}" PARENT_SCOPE)
endfunction()

function(spark_configure_module_abi TARGET_NAME)
    if(NOT TARGET ${TARGET_NAME})
        message(FATAL_ERROR "spark_configure_module_abi: target '${TARGET_NAME}' does not exist")
    endif()

    cmake_parse_arguments(SPARK_ABI "" "SDK_VERSION" "" ${ARGN})
    if(NOT SPARK_ABI_SDK_VERSION)
        get_property(_sdk_version GLOBAL PROPERTY SPARK_MODULE_CURRENT_SDK_VERSION)
        if(NOT _sdk_version)
            message(FATAL_ERROR
                "spark_configure_module_abi: Spark SDK version was not initialized")
        endif()
    else()
        set(_sdk_version "${SPARK_ABI_SDK_VERSION}")
    endif()

    get_property(_descriptor_version GLOBAL PROPERTY SPARK_MODULE_ABI_DESCRIPTOR_VERSION)
    get_property(_descriptor_size GLOBAL PROPERTY SPARK_MODULE_ABI_DESCRIPTOR_SIZE)
    get_property(_runtime_abi_version GLOBAL PROPERTY SPARK_MODULE_RUNTIME_ABI_VERSION)
    if(NOT _descriptor_version OR NOT _descriptor_size OR NOT _runtime_abi_version)
        message(FATAL_ERROR
            "spark_configure_module_abi: Spark module ABI descriptor values were not initialized")
    endif()

    if(MSVC)
        set(_compiler_family 1)
        set(_compiler_abi_version "${MSVC_VERSION}")
        set(_runtime_library "$<IF:$<CONFIG:Debug>,2,1>")
        # SparkEngine publishes _ITERATOR_DEBUG_LEVEL=1 for its Debug ABI.
        set(_iterator_debug_level "$<IF:$<CONFIG:Debug>,1,0>")
    elseif(CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        # clang-cl defines _MSC_VER, so mirror ModuleABI.h's first branch and
        # encode its simulated MSVC ABI version rather than the Clang version.
        string(REGEX MATCH "^([0-9]+)\\.([0-9]+)" _compiler_version_match
            "${CMAKE_CXX_SIMULATE_VERSION}")
        if(NOT _compiler_version_match)
            message(FATAL_ERROR
                "spark_configure_module_abi: cannot parse simulated MSVC version '${CMAKE_CXX_SIMULATE_VERSION}'")
        endif()
        set(_compiler_family 1)
        math(EXPR _compiler_abi_version "${CMAKE_MATCH_1} * 100 + ${CMAKE_MATCH_2}")
        set(_runtime_library "$<IF:$<CONFIG:Debug>,2,1>")
        set(_iterator_debug_level "$<IF:$<CONFIG:Debug>,1,0>")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|AppleClang")
        set(_compiler_family 2)
        string(REGEX MATCH "^([0-9]+)\\.([0-9]+)" _compiler_version_match
            "${CMAKE_CXX_COMPILER_VERSION}")
        if(NOT _compiler_version_match)
            message(FATAL_ERROR
                "spark_configure_module_abi: cannot parse Clang version '${CMAKE_CXX_COMPILER_VERSION}'")
        endif()
        math(EXPR _compiler_abi_version "${CMAKE_MATCH_1} * 100 + ${CMAKE_MATCH_2}")
        set(_runtime_library 0)
        set(_iterator_debug_level 0)
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(_compiler_family 3)
        string(REGEX MATCH "^([0-9]+)\\.([0-9]+)" _compiler_version_match
            "${CMAKE_CXX_COMPILER_VERSION}")
        if(NOT _compiler_version_match)
            message(FATAL_ERROR
                "spark_configure_module_abi: cannot parse GCC version '${CMAKE_CXX_COMPILER_VERSION}'")
        endif()
        math(EXPR _compiler_abi_version "${CMAKE_MATCH_1} * 100 + ${CMAKE_MATCH_2}")
        set(_runtime_library 0)
        set(_iterator_debug_level 0)
    else()
        set(_compiler_family 0)
        set(_compiler_abi_version 0)
        set(_runtime_library 0)
        set(_iterator_debug_level 0)
    endif()

    _spark_detect_cxx_language_abi(_cxx_language_abi)
    target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)

    # The sidecar binds binary_sha256 to the linked image. On ELF, `cmake
    # --install` rewrites a build-tree RUNPATH to INSTALL_RPATH, so the
    # installed module no longer matches its hash and ModuleManager rejects it
    # before dlopen (PLT-210). Linking with the install RUNPATH keeps the build
    # and installed images byte-identical, so the sidecar hashes both.
    if(CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF")
        set_target_properties(${TARGET_NAME} PROPERTIES BUILD_WITH_INSTALL_RPATH ON)
    endif()

    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-DMODULE_PATH=$<TARGET_FILE:${TARGET_NAME}>"
            "-DSIDECAR_PATH=$<TARGET_FILE:${TARGET_NAME}>.sparkabi"
            "-DDESCRIPTOR_VERSION=${_descriptor_version}"
            "-DDESCRIPTOR_SIZE=${_descriptor_size}"
            "-DSDK_VERSION=${_sdk_version}"
            "-DRUNTIME_ABI_VERSION=${_runtime_abi_version}"
            "-DCOMPILER_FAMILY=${_compiler_family}"
            "-DCOMPILER_ABI_VERSION=${_compiler_abi_version}"
            "-DCXX_LANGUAGE_LEVEL=${_cxx_language_abi}"
            "-DRUNTIME_LIBRARY=${_runtime_library}"
            "-DITERATOR_DEBUG_LEVEL=${_iterator_debug_level}"
            "-DCMAKE_SIZEOF_VOID_P=${CMAKE_SIZEOF_VOID_P}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WriteSparkModuleABI.cmake"
        COMMENT "Writing ${TARGET_NAME} pre-load ABI sidecar"
        VERBATIM)
endfunction()

#[=============================================================================[
  spark_configure_module_imgui(<target>)

  Gives a Windows game module its in-game ImGui UI when the shared `imgui`
  target exists: the DLL statically links its own ImGui object code and
  SPARK_HAS_IMGUI=1 compiles its UI draw paths (IModule::OnImGui ->
  RenderDebugUI/HUD code). The engine executable owns the one live context and
  injects it, with its allocators, through the module's SparkModuleInjectImGui
  export (SparkSDK ModuleDllMain.h), so module draws land in the game-mode
  overlay. This is independent of ENABLE_EDITOR, which only selects whether the
  SparkEditor target is built and is never a compile definition.

  POSIX modules are left without ImGui: they resolve engine symbols from the
  host executable, which has no game-mode ImGui overlay there, so their
  SPARK_HAS_IMGUI-guarded UI compiles out.

  Only the engine's own in-tree `imgui` target qualifies. The root
  CMakeLists.txt sets SPARK_ENGINE_IMGUI_FOR_MODULES after it builds that
  target; an external project that merely has some target named `imgui` (its
  own ImGui version or config) is left alone, because the engine would inject
  its ImGuiContext into that mismatched copy through SparkModuleInjectImGui.
#]=============================================================================]
function(spark_configure_module_imgui TARGET_NAME)
    if(NOT WIN32 OR NOT SPARK_ENGINE_IMGUI_FOR_MODULES OR NOT TARGET imgui)
        return()
    endif()
    get_target_property(_spark_module_defs ${TARGET_NAME} COMPILE_DEFINITIONS)
    if(_spark_module_defs AND "SPARK_HAS_IMGUI=1" IN_LIST _spark_module_defs)
        return() # the module already wires ImGui itself (SparkGameMMOFPS)
    endif()
    target_link_libraries(${TARGET_NAME} PRIVATE imgui)
    target_compile_definitions(${TARGET_NAME} PRIVATE SPARK_HAS_IMGUI=1)
endfunction()

function(spark_add_game_module TARGET_NAME)
    add_library(${TARGET_NAME} SHARED ${ARGN})

    # Export macros
    target_compile_definitions(${TARGET_NAME} PRIVATE
        SPARK_MODULE_DLL
        SPARK_GAME_DLL
    )

    if(WIN32)
        set(_spark_module_link_target Spark::SparkRuntime)
        if(NOT TARGET ${_spark_module_link_target} AND TARGET SparkRuntime)
            set(_spark_module_link_target SparkRuntime)
        elseif(NOT TARGET ${_spark_module_link_target} AND TARGET Spark::SparkPublicSDK)
            set(_spark_module_link_target Spark::SparkPublicSDK)
        elseif(NOT TARGET ${_spark_module_link_target} AND TARGET SparkPublicSDK)
            set(_spark_module_link_target SparkPublicSDK)
        endif()
    else()
        set(_spark_module_link_target Spark::SparkPublicSDK)
        if(NOT TARGET ${_spark_module_link_target} AND TARGET SparkPublicSDK)
            set(_spark_module_link_target SparkPublicSDK)
        elseif(NOT TARGET ${_spark_module_link_target} AND TARGET Spark::SparkEngineInterface)
            set(_spark_module_link_target Spark::SparkEngineInterface)
        elseif(NOT TARGET ${_spark_module_link_target} AND TARGET SparkEngineInterface)
            set(_spark_module_link_target SparkEngineInterface)
        endif()
    endif()
    if(NOT TARGET ${_spark_module_link_target})
        message(FATAL_ERROR
            "spark_add_game_module: required engine target '${_spark_module_link_target}' is unavailable")
    endif()
    target_link_libraries(${TARGET_NAME} PRIVATE ${_spark_module_link_target})

    # Include public SDK headers only (never SparkEngine/Source or ThirdParty)
    if(DEFINED SPARK_ENGINE_INCLUDE_DIR)
        target_include_directories(${TARGET_NAME} PRIVATE
            ${SPARK_ENGINE_INCLUDE_DIR}
            ${SPARK_ENGINE_INCLUDE_DIR}/Spark
        )
    endif()

    # C++23
    target_compile_features(${TARGET_NAME} PRIVATE cxx_std_23)

    # Platform-specific settings
    if(MSVC)
        set_property(TARGET ${TARGET_NAME} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()

    spark_configure_module_abi(${TARGET_NAME})
    spark_configure_module_imgui(${TARGET_NAME})

    # Stable-v1 packages bind first-party game-module DLLs to the engine
    # release version. Standalone consumers without the Windows resource helper
    # retain the existing ABI-only behavior.
    if(WIN32 AND COMMAND spark_target_windows_version_info)
        spark_target_windows_version_info(${TARGET_NAME})
    endif()

    message(STATUS
        "spark_add_game_module: ${TARGET_NAME} configured with ${_spark_module_link_target}")
endfunction()

#[=============================================================================[
  spark_stage_game_module_content - stage a module's runtime content where the
  engine executable reads it.

    spark_stage_game_module_content(<target>
        [DIRECTORIES <runtime-relative dir>...]
        [COPY_DIRECTORIES <source dir> <runtime-relative dir> [...]]
        [COPY_FILES <runtime-relative dir> <file>...])

  Modules resolve content (Assets/..., Shaders/...) relative to the engine's
  working directory, which is the directory of the SparkEngine executable. In an
  in-tree build that is $<TARGET_FILE_DIR:SparkEngine>; on Windows it equals the
  module DLL directory, but on ELF/Mach-O hosts the module is a LIBRARY and lands
  in lib/ while the engine runs from bin/ (PLT-210). A standalone module build
  has no SparkEngine target, so content is staged next to the module, which the
  standalone projects place in their own bin/.

  All steps run as POST_BUILD commands of <target>. $<TARGET_FILE_DIR:SparkEngine>
  does not add a target dependency (CMP0112), so this cannot form a cycle with
  the engine's own post-build copy of the module binary.
#]=============================================================================]
function(spark_stage_game_module_content TARGET_NAME)
    if(NOT TARGET ${TARGET_NAME})
        message(FATAL_ERROR "spark_stage_game_module_content: target '${TARGET_NAME}' does not exist")
    endif()
    cmake_parse_arguments(PARSE_ARGV 1 SPARK_STAGE "" "" "DIRECTORIES;COPY_DIRECTORIES;COPY_FILES")
    if(SPARK_STAGE_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR
            "spark_stage_game_module_content: unknown arguments: ${SPARK_STAGE_UNPARSED_ARGUMENTS}")
    endif()

    if(TARGET SparkEngine)
        set(_runtime_dir "$<TARGET_FILE_DIR:SparkEngine>")
    else()
        set(_runtime_dir "$<TARGET_FILE_DIR:${TARGET_NAME}>")
    endif()

    set(_commands "")
    foreach(_relative_dir IN LISTS SPARK_STAGE_DIRECTORIES)
        list(APPEND _commands COMMAND "${CMAKE_COMMAND}" -E make_directory "${_runtime_dir}/${_relative_dir}")
    endforeach()

    list(LENGTH SPARK_STAGE_COPY_DIRECTORIES _copy_directory_length)
    math(EXPR _copy_directory_odd "${_copy_directory_length} % 2")
    if(_copy_directory_odd)
        message(FATAL_ERROR
            "spark_stage_game_module_content: COPY_DIRECTORIES needs <source dir> <runtime-relative dir> pairs")
    endif()
    while(SPARK_STAGE_COPY_DIRECTORIES)
        list(POP_FRONT SPARK_STAGE_COPY_DIRECTORIES _source_dir _relative_dir)
        if(NOT IS_DIRECTORY "${_source_dir}")
            message(FATAL_ERROR "spark_stage_game_module_content: source directory '${_source_dir}' does not exist")
        endif()
        list(APPEND _commands
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_runtime_dir}/${_relative_dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_source_dir}" "${_runtime_dir}/${_relative_dir}")
    endwhile()

    if(SPARK_STAGE_COPY_FILES)
        list(POP_FRONT SPARK_STAGE_COPY_FILES _relative_dir)
        list(APPEND _commands COMMAND "${CMAKE_COMMAND}" -E make_directory "${_runtime_dir}/${_relative_dir}")
        if(SPARK_STAGE_COPY_FILES)
            list(APPEND _commands
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${SPARK_STAGE_COPY_FILES}
                    "${_runtime_dir}/${_relative_dir}/")
        endif()
    endif()

    if(NOT _commands)
        message(FATAL_ERROR "spark_stage_game_module_content: nothing to stage for '${TARGET_NAME}'")
    endif()
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        ${_commands}
        COMMENT "Staging ${TARGET_NAME} runtime content"
        VERBATIM)
endfunction()

# An explicit, untyped -DSPARK_MODULE_CXX_LANGUAGE_ABI=<value> override (the
# cross-compiling path in _spark_detect_cxx_language_abi) is read with
# if(DEFINED) and would otherwise stay UNINITIALIZED in the cache. Declaring it
# without FORCE keeps the value and marks it consumed for SparkOptionGuard.cmake.
get_property(_spark_abi_cache_type CACHE SPARK_MODULE_CXX_LANGUAGE_ABI PROPERTY TYPE)
if(_spark_abi_cache_type STREQUAL "UNINITIALIZED")
    set(SPARK_MODULE_CXX_LANGUAGE_ABI "${SPARK_MODULE_CXX_LANGUAGE_ABI}" CACHE STRING
        "Exact _MSVC_LANG/__cplusplus value for Spark module compatibility (explicit override)")
endif()
unset(_spark_abi_cache_type)
