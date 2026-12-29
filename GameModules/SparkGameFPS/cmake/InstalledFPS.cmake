# Compile the complete module with only the installed public SDK. An unrelated
# dependency's include directories must not conceal private-header regressions.
function(spark_add_installed_fps)
    set(_source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source")
    set(_public "${CMAKE_CURRENT_BINARY_DIR}/fps-public-sdk")
    if(NOT EXISTS "${SPARK_ENGINE_INCLUDE_DIR}/Spark/SparkSDK.h")
        message(FATAL_ERROR "SparkGameFPS needs a complete installed Spark SDK")
    endif()
    file(GLOB_RECURSE _headers CONFIGURE_DEPENDS "${SPARK_ENGINE_INCLUDE_DIR}/Spark/*")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_headers})
    file(REMOVE_RECURSE "${_public}/Spark")
    file(COPY "${SPARK_ENGINE_INCLUDE_DIR}/Spark" DESTINATION "${_public}")
    file(GLOB_RECURSE _sources CONFIGURE_DEPENDS "${_source}/*.cpp")

    add_library(SparkGameFPSObjects OBJECT ${_sources})
    if(DEFINED SPARK_GENERATED_INCLUDE_DIR
       AND EXISTS "${SPARK_GENERATED_INCLUDE_DIR}/Spark/GeneratedVersion.h"
       AND NOT EXISTS "${_public}/Spark/GeneratedVersion.h")
        configure_file("${SPARK_GENERATED_INCLUDE_DIR}/Spark/GeneratedVersion.h"
            "${_public}/Spark/GeneratedVersion.h" COPYONLY)
    endif()
    set_target_properties(SparkGameFPSObjects PROPERTIES
        CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    target_compile_features(SparkGameFPSObjects PRIVATE cxx_std_23)
    target_include_directories(SparkGameFPSObjects PRIVATE "${_source}" "${_public}")
    target_compile_definitions(SparkGameFPSObjects PRIVATE SPARK_GAME_DLL SPARK_MODULE_DLL
        "$<TARGET_PROPERTY:${SPARK_ENGINE_LIBRARIES},INTERFACE_COMPILE_DEFINITIONS>")
    target_compile_options(SparkGameFPSObjects PRIVATE
        "$<TARGET_PROPERTY:${SPARK_ENGINE_LIBRARIES},INTERFACE_COMPILE_OPTIONS>")
    # On SDL platforms the public native types include SDL.h. Inherit just
    # that dependency's includes, never the private engine include tree.
    if(NOT WIN32 AND TARGET SDL2::SDL2)
        target_include_directories(SparkGameFPSObjects SYSTEM PRIVATE
            "$<TARGET_PROPERTY:SDL2::SDL2,INTERFACE_INCLUDE_DIRECTORIES>")
    endif()
    # In-tree Windows builds inject the host ImGui context into the FPS HUD.
    # Expose only the shared imgui headers (never SparkEngine/Source or other ThirdParty).
    if(WIN32 AND SPARK_ENGINE_IMGUI_FOR_MODULES AND TARGET imgui)
        target_compile_definitions(SparkGameFPSObjects PRIVATE SPARK_HAS_IMGUI=1)
        target_include_directories(SparkGameFPSObjects SYSTEM PRIVATE
            "$<TARGET_PROPERTY:imgui,INTERFACE_INCLUDE_DIRECTORIES>")
    endif()
    if(MSVC)
        target_compile_options(SparkGameFPSObjects PRIVATE /bigobj /utf-8)
    endif()

    # Negative boundary guard: refuse any private engine header path on SparkGameFPSObjects.
    get_target_property(_fps_obj_includes SparkGameFPSObjects INCLUDE_DIRECTORIES)
    foreach(_inc IN LISTS _fps_obj_includes)
        if(_inc MATCHES "SparkEngine/Source" OR _inc MATCHES "include/SparkEngine")
            message(FATAL_ERROR
                "SparkGameFPSObjects must compile against the public SDK only; private include path leaked: ${_inc}")
        endif()
    endforeach()

    # Use the module helper for platform linkage and the hash-bound sidecar.
    # No private engine usage requirement can propagate to the object target.
    if(NOT "OBJECTS_ONLY" IN_LIST ARGN)
        spark_add_game_module(SparkGameFPS $<TARGET_OBJECTS:SparkGameFPSObjects>)
    endif()
endfunction()
