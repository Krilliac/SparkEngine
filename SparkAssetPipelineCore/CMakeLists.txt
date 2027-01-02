cmake_minimum_required(VERSION 3.25)
project(SparkAssetPipelineCore LANGUAGES CXX)
add_library(SparkAssetPipelineCore STATIC
    src/AssetCooker.cpp
    src/MeshOptimizeProcessor.cpp
    src/ShaderCookProcessor.cpp
    src/TextureCookProcessor.cpp
    src/TextureImage.cpp
)
if(WIN32)
    target_link_libraries(SparkAssetPipelineCore PRIVATE ole32 windowscodecs)
elseif(TARGET miniz)
    target_link_libraries(SparkAssetPipelineCore PRIVATE miniz)
else()
    enable_language(C)
    set(_spark_miniz_root "${CMAKE_CURRENT_SOURCE_DIR}/../ThirdParty/Utils/miniz")
    add_library(SparkAssetPipelineMiniz STATIC
        "${_spark_miniz_root}/miniz.c"
        "${_spark_miniz_root}/miniz_tdef.c"
        "${_spark_miniz_root}/miniz_tinfl.c"
    )
    include(GenerateExportHeader)
    generate_export_header(SparkAssetPipelineMiniz
        BASE_NAME miniz
        EXPORT_FILE_NAME "${CMAKE_CURRENT_BINARY_DIR}/miniz-export/miniz_export.h"
    )
    target_include_directories(SparkAssetPipelineMiniz PUBLIC
        "${_spark_miniz_root}"
        "${CMAKE_CURRENT_BINARY_DIR}/miniz-export"
    )
    target_compile_definitions(SparkAssetPipelineMiniz PUBLIC MINIZ_STATIC_DEFINE)
    target_link_libraries(SparkAssetPipelineCore PRIVATE SparkAssetPipelineMiniz)
endif()
target_include_directories(SparkAssetPipelineCore PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(SparkAssetPipelineCore PUBLIC cxx_std_23)
if(MSVC)
    target_compile_options(SparkAssetPipelineCore PRIVATE /W4 /permissive-)
else()
    target_compile_options(SparkAssetPipelineCore PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(SparkAssetPipelineCore PROPERTIES FOLDER "Tools")

if(BUILD_TESTS)
    enable_testing()
    add_executable(SparkAssetPipelineCoreTests tests/AssetCookerTests.cpp)
    target_link_libraries(SparkAssetPipelineCoreTests PRIVATE SparkAssetPipelineCore)
    add_test(NAME SparkAssetPipelineCoreTests COMMAND SparkAssetPipelineCoreTests)
    set_tests_properties(SparkAssetPipelineCoreTests PROPERTIES TIMEOUT 60 LABELS "asset-pipeline;unit")
endif()
