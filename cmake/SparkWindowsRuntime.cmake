include_guard(GLOBAL)

# SparkEngineLib is a private build input here. Only the Windows runtime DLL
# owns engine code in the player process. It publishes an import library and
# native SDK compile requirements, without propagating the source tree or the
# static archive's dependency graph into modules.
function(spark_configure_windows_runtime)
    find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
    set(_api "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/SparkRuntimeExports.txt")
    set(_generate "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/spark_runtime_exports.py")
    set(_def "${CMAKE_CURRENT_BINARY_DIR}/runtime/$<CONFIG>/SparkRuntime.def")
    add_custom_command(OUTPUT "${_def}"
        COMMAND "${Python3_EXECUTABLE}" -B "${_generate}" --library "$<TARGET_FILE:SparkEngineLib>"
            --api "${_api}" --output "${_def}"
        DEPENDS SparkEngineLib "${_generate}" "${_api}"
        COMMENT "Selecting native SparkRuntime exports for $<CONFIG>"
        VERBATIM)
    target_sources(SparkRuntime PRIVATE "${_def}")
    set_target_properties(SparkRuntime PROPERTIES PREFIX "")
    target_link_libraries(SparkRuntime PRIVATE SparkEngineLib)
    target_compile_features(SparkRuntime INTERFACE cxx_std_23)
    target_include_directories(SparkRuntime INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/SparkSDK/Include>"
        "$<BUILD_INTERFACE:${SPARK_GENERATED_INCLUDE_DIR}>"
        "$<INSTALL_INTERFACE:include>")
    target_compile_definitions(SparkRuntime INTERFACE SPARK_SHARED_RUNTIME=1)
    if(MSVC)
        target_compile_options(SparkRuntime INTERFACE /Zc:preprocessor)
    endif()
endfunction()

# Internal clients (host and legacy modules) still use engine headers. Keep
# their compiler inputs separate from the exported SDK module interface.
function(spark_internal_runtime_headers target)
    target_include_directories(${target} PRIVATE "$<TARGET_PROPERTY:SparkEngineLib,INTERFACE_INCLUDE_DIRECTORIES>")
    target_compile_definitions(${target} PRIVATE "$<TARGET_PROPERTY:SparkEngineLib,INTERFACE_COMPILE_DEFINITIONS>")
endfunction()

# Shared zero-private-header files installed into the minimal `game-sdk` component
# across Windows and POSIX hosts.
function(spark_install_game_sdk_common)
    spark_install_tracked_directory(SOURCE SparkSDK/Include/Spark DESTINATION include/Spark COMPONENT game-sdk)
    install(FILES "${SPARK_GENERATED_INCLUDE_DIR}/Spark/GeneratedVersion.h"
        DESTINATION include/Spark COMPONENT game-sdk EXCLUDE_FROM_ALL)
    install(FILES
        "${CMAKE_BINARY_DIR}/SparkEngineConfig.cmake"
        "${CMAKE_BINARY_DIR}/SparkEngineConfigVersion.cmake"
        "${CMAKE_SOURCE_DIR}/cmake/SparkGameModule.cmake"
        "${CMAKE_SOURCE_DIR}/cmake/WriteSparkModuleABI.cmake"
        DESTINATION lib/cmake/SparkEngine COMPONENT game-sdk EXCLUDE_FROM_ALL)
    install(FILES "${CMAKE_BINARY_DIR}/SparkEngineLicense.txt"
        DESTINATION share/SparkEngine/sdk RENAME LICENSE.txt COMPONENT game-sdk EXCLUDE_FROM_ALL)
    install(FILES "${SPARK_THIRD_PARTY_NOTICES_FILE}"
        DESTINATION share/SparkEngine/sdk RENAME THIRD_PARTY_NOTICES.txt COMPONENT game-sdk EXCLUDE_FROM_ALL)
    install(FILES "${CMAKE_SOURCE_DIR}/SparkSDK/README.md" "${CMAKE_SOURCE_DIR}/SparkSDK/API-REFERENCE.md"
        "${CMAKE_SOURCE_DIR}/SparkSDK/MIGRATION.md"
        DESTINATION share/SparkEngine/sdk COMPONENT game-sdk EXCLUDE_FROM_ALL)
endfunction()

function(spark_install_windows_runtime)
    get_target_property(_definitions SparkEngineLib INTERFACE_COMPILE_DEFINITIONS)
    target_compile_definitions(SparkRuntime INTERFACE ${_definitions})
    set(_runtime_export_targets SparkRuntime)
    if(TARGET SparkPublicSDK)
        list(APPEND _runtime_export_targets SparkPublicSDK)
    endif()
    install(TARGETS ${_runtime_export_targets} EXPORT SparkRuntimeTargets
        RUNTIME DESTINATION bin COMPONENT ${SPARK_INSTALL_COMPONENT_RUNTIME}
        ARCHIVE DESTINATION lib COMPONENT ${SPARK_INSTALL_COMPONENT_SDK})
    # A standalone SDK prefix must also be usable without the runtime component.
    install(FILES "$<TARGET_FILE:SparkRuntime>" DESTINATION bin COMPONENT ${SPARK_INSTALL_COMPONENT_SDK})
    install(EXPORT SparkRuntimeTargets FILE SparkRuntimeTargets.cmake NAMESPACE Spark::
        DESTINATION lib/cmake/SparkEngine COMPONENT ${SPARK_INSTALL_COMPONENT_SDK})

    # A minimal standalone prefix for game developers. There is no copy of the
    # engine archive, internal headers or static tool dependency exports here.
    install(FILES "$<TARGET_FILE:SparkRuntime>" DESTINATION bin COMPONENT game-sdk EXCLUDE_FROM_ALL)
    install(FILES "$<TARGET_LINKER_FILE:SparkRuntime>" DESTINATION lib COMPONENT game-sdk EXCLUDE_FROM_ALL)
    install(EXPORT SparkRuntimeTargets FILE SparkRuntimeTargets.cmake NAMESPACE Spark::
        DESTINATION lib/cmake/SparkEngine COMPONENT game-sdk EXCLUDE_FROM_ALL)
    spark_install_game_sdk_common()
endfunction()

function(spark_install_posix_game_sdk)
    get_target_property(_definitions SparkEngineLib INTERFACE_COMPILE_DEFINITIONS)
    if(_definitions)
        # SDL belongs to the engine. The header-only SDK has no SDL dependency
        # in either the build tree or the installed game-sdk component.
        list(REMOVE_ITEM _definitions SPARK_SDL2_AVAILABLE)
        target_compile_definitions(SparkPublicSDK INTERFACE ${_definitions})
    endif()
    install(TARGETS SparkPublicSDK EXPORT SparkPublicSDKTargets
        INCLUDES DESTINATION include)
    install(EXPORT SparkPublicSDKTargets FILE SparkPublicSDKTargets.cmake NAMESPACE Spark::
        DESTINATION lib/cmake/SparkEngine COMPONENT ${SPARK_INSTALL_COMPONENT_SDK})
    # Zero-private-header standalone game SDK component on Linux/macOS.
    install(EXPORT SparkPublicSDKTargets FILE SparkPublicSDKTargets.cmake NAMESPACE Spark::
        DESTINATION lib/cmake/SparkEngine COMPONENT game-sdk EXCLUDE_FROM_ALL)
    spark_install_game_sdk_common()
endfunction()
