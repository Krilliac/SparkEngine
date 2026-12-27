# Compile the complete module before linking any engine target. The installed
# archive exports include/SparkEngine as well as include/Spark, so using its
# include directories here would conceal a regression to private headers.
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
    set_target_properties(SparkGameFPSObjects PROPERTIES
        CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    target_compile_features(SparkGameFPSObjects PRIVATE cxx_std_23)
    target_include_directories(SparkGameFPSObjects PRIVATE "${_source}" "${_public}")
    target_compile_definitions(SparkGameFPSObjects PRIVATE SPARK_GAME_DLL SPARK_MODULE_DLL
        "$<TARGET_PROPERTY:Spark::SparkEngineLib,INTERFACE_COMPILE_DEFINITIONS>")
    target_compile_options(SparkGameFPSObjects PRIVATE
        "$<TARGET_PROPERTY:Spark::SparkEngineLib,INTERFACE_COMPILE_OPTIONS>")
    # On SDL platforms the public native types include SDL.h. Inherit just
    # that dependency's includes, never the private engine include tree.
    if(NOT WIN32 AND TARGET SDL2::SDL2)
        target_include_directories(SparkGameFPSObjects SYSTEM PRIVATE
            "$<TARGET_PROPERTY:SDL2::SDL2,INTERFACE_INCLUDE_DIRECTORIES>")
    endif()
    if(MSVC)
        target_compile_options(SparkGameFPSObjects PRIVATE /bigobj /utf-8)
    endif()

    # Use the installed module helper for platform linkage and the hash-bound
    # sidecar. No engine usage requirement can propagate to the object target.
    spark_add_game_module(SparkGameFPS $<TARGET_OBJECTS:SparkGameFPSObjects>)
endfunction()
