cmake_minimum_required(VERSION 3.25)

project(SparkEditor VERSION ${SPARK_ENGINE_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Shared ImGui target (used by SparkEditor and SparkLauncher).
include("${CMAKE_SOURCE_DIR}/cmake/BuildImGui.cmake")

if(NOT IMGUI_FOUND)
    message(FATAL_ERROR "Dear ImGui is required for SparkEditor but was not found!")
endif()

# Collect source files
file(GLOB_RECURSE SPARK_EDITOR_SOURCES
    CONFIGURE_DEPENDS
    "Source/*.cpp"
    "Source/*.h"
    "Source/*.hpp"
)

# Remove test and variant files
spark_exclude_sources_matching(SPARK_EDITOR_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}" ".*[Tt]est.*")
spark_exclude_sources_matching(SPARK_EDITOR_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}" ".*[Ee]xample.*")
list(FILTER SPARK_EDITOR_SOURCES EXCLUDE REGEX ".*main_debug\\.cpp$")
list(FILTER SPARK_EDITOR_SOURCES EXCLUDE REGEX ".*_Fixed\\.cpp$")
list(FILTER SPARK_EDITOR_SOURCES EXCLUDE REGEX ".*_Enhanced\\.cpp$")
list(FILTER SPARK_EDITOR_SOURCES EXCLUDE REGEX ".*_Updated\\.cpp$")
list(FILTER SPARK_EDITOR_SOURCES EXCLUDE REGEX ".*_EngineIntegrated\\.cpp$")
list(FILTER SPARK_EDITOR_SOURCES EXCLUDE REGEX ".*_AutoConnect\\.(cpp|h)$")

# Exclude editor's own SparkConsole.cpp — SparkEngineLib provides the real implementation.
# Also don't manually append Logger.cpp; it comes from SparkEngineLib too.
list(FILTER SPARK_EDITOR_SOURCES EXCLUDE REGEX ".*/Utils/SparkConsole\\.cpp$")

# Create executable
if(WIN32)
    add_executable(SparkEditor WIN32 ${SPARK_EDITOR_SOURCES})
    target_link_libraries(SparkEditor PRIVATE windowscodecs ole32 mfuuid)
else()
    add_executable(SparkEditor ${SPARK_EDITOR_SOURCES})
endif()

# Include directories
target_include_directories(SparkEditor PRIVATE
    "Source"
    "${CMAKE_SOURCE_DIR}/Shared"
    "${CMAKE_SOURCE_DIR}/SparkDaemon/src"
    "${CMAKE_SOURCE_DIR}/SparkEngine/Source"
    "${CMAKE_SOURCE_DIR}/SparkSDK/Include"
)

if(IMGUI_FOUND)
    target_include_directories(SparkEditor PRIVATE
        "${IMGUI_INCLUDE_DIR}"
        "${IMGUI_INCLUDE_DIR}/backends"
    )
endif()

# Preprocessor definitions
target_compile_definitions(SparkEditor PRIVATE
    SPARK_EDITOR_BUILD
    EDITOR_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    EDITOR_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    EDITOR_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    ENGINE_INTEGRATION_ENABLED
)

if(WIN32)
    target_compile_definitions(SparkEditor PRIVATE
        GRAPHICS_API_DX11
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
else()
    target_compile_definitions(SparkEditor PRIVATE
        GRAPHICS_API_OPENGL
        SPARK_EDITOR_LINUX
    )
endif()

target_compile_definitions(SparkEditor PRIVATE
    $<$<CONFIG:Debug>:
        SPARK_DEBUG
        ENABLE_ASSERTIONS
        ENABLE_LOGGING
        ENABLE_PROFILING
        IMGUI_DEBUG
    >
)

target_compile_definitions(SparkEditor PRIVATE
    $<$<CONFIG:Release>:
        SPARK_RELEASE
        NDEBUG
    >
)

# Compiler options
if(MSVC)
    target_compile_options(SparkEditor PRIVATE
        /W3 /MP /bigobj /std:c++latest
        /wd4005 /wd4996 /wd4244 /wd4267 /wd4251 /wd4275
        $<$<CONFIG:Release>:/O2 /Oi /Ot /Oy /GL>
        $<$<CONFIG:Debug>:/Od /RTC1>
    )

    target_link_options(SparkEditor PRIVATE
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    )

    target_link_libraries(SparkEditor PRIVATE legacy_stdio_definitions)
else()
    target_compile_options(SparkEditor PRIVATE
        -Wall -Wextra -Wpedantic
        $<$<CONFIG:Release>:-O2>
        $<$<CONFIG:Debug>:-O0 -g>
    )
endif()

# Link libraries
if(TARGET SparkEngineLib)
    target_link_libraries(SparkEditor PRIVATE SparkEngineLib)
endif()

if(IMGUI_FOUND)
    target_link_libraries(SparkEditor PRIVATE imgui)
endif()

# Spark UI kit: style, fonts, DPI, runtime and widgets over the SparkUITokens palette (the root
# CMakeLists links SparkUITokens). Core/EditorPreferences*.cpp come in through the source glob.
if(TARGET SparkUIKit)
    target_link_libraries(SparkEditor PRIVATE SparkUIKit)
endif()

if(WIN32)
    target_link_libraries(SparkEditor PRIVATE
        d3d11 dxgi d3dcompiler dxguid
        kernel32 user32 gdi32 winspool comdlg32 advapi32 shell32 ole32 oleaut32 uuid
        odbc32 odbccp32 winmm shlwapi comctl32 version dwmapi
    )
    # Application icon (IDI_SPARK_APP) for the window class, taskbar and Explorer.
    target_sources(SparkEditor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/resources/SparkEditor.rc")
    if(MSVC)
        # longPathAware; the linker merges it with the manifest it generates.
        target_sources(SparkEditor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/resources/SparkEditor.manifest")
    endif()
else()
    # Linux libraries (ImGui ships its own GL loader — no GLEW needed)
    # SDL2 may come from ThirdParty submodule or system install
    if(NOT TARGET SDL2::SDL2 AND NOT TARGET SDL2)
        find_package(SDL2 REQUIRED)
    endif()
    find_package(OpenGL REQUIRED)

    if(TARGET SDL2::SDL2)
        target_link_libraries(SparkEditor PRIVATE SDL2::SDL2)
    elseif(TARGET SDL2)
        target_link_libraries(SparkEditor PRIVATE SDL2)
    else()
        target_include_directories(SparkEditor PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(SparkEditor PRIVATE ${SDL2_LIBRARIES})
    endif()

    target_link_libraries(SparkEditor PRIVATE OpenGL::GL)
    find_package(Threads REQUIRED)
    target_link_libraries(SparkEditor PRIVATE Threads::Threads)
    if(NOT APPLE)
        target_link_libraries(SparkEditor PRIVATE dl)
    endif()
endif()

if(TARGET miniz)
    target_link_libraries(SparkEditor PRIVATE miniz)
endif()

# Post-build steps
add_custom_command(TARGET SparkEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SparkEditor>/EditorAssets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SparkEditor>/EditorAssets/Icons"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SparkEditor>/EditorAssets/Themes"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SparkEditor>/EditorAssets/Layouts"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SparkEditor>/Projects"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SparkEditor>/Temp"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SparkEditor>/EditorAssets/Fonts"
    COMMENT "Creating SparkEditor directory structure"
)

# Stage the Spark UI fonts (and their licences) to EditorAssets/Fonts next to the executable.
spark_stage_ui_fonts(SparkEditor)

# Dependencies
if(TARGET SparkEngine)
    add_dependencies(SparkEditor SparkEngine)
    add_custom_command(TARGET SparkEditor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SparkEngine>
            $<TARGET_FILE_DIR:SparkEditor>/$<TARGET_FILE_NAME:SparkEngine>
        COMMENT "Installing SparkEngine for editor integration"
    )
endif()

if(TARGET SparkConsole)
    add_dependencies(SparkEditor SparkConsole)
    add_custom_command(TARGET SparkEditor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SparkConsole>
            $<TARGET_FILE_DIR:SparkEditor>/$<TARGET_FILE_NAME:SparkConsole>
        COMMENT "Installing SparkConsole for editor debugging"
    )
endif()

if(TARGET SparkCooker)
    add_dependencies(SparkEditor SparkCooker)
    add_custom_command(TARGET SparkEditor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SparkCooker>
            $<TARGET_FILE_DIR:SparkEditor>/$<TARGET_FILE_NAME:SparkCooker>
        COMMENT "Installing SparkCooker for editor build/cook workflows"
    )
endif()

if(TARGET SparkAutomation)
    add_dependencies(SparkEditor SparkAutomation)
    add_custom_command(TARGET SparkEditor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SparkAutomation>
            $<TARGET_FILE_DIR:SparkEditor>/$<TARGET_FILE_NAME:SparkAutomation>
        COMMENT "Installing SparkAutomation for editor package smoke tests"
    )
endif()

foreach(_spark_editor_service SparkServer SparkGateway SparkDaemon SparkCollabServer SparkOrchestrator)
    if(TARGET ${_spark_editor_service})
        add_dependencies(SparkEditor ${_spark_editor_service})
        add_custom_command(TARGET SparkEditor POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:${_spark_editor_service}>
                $<TARGET_FILE_DIR:SparkEditor>/$<TARGET_FILE_NAME:${_spark_editor_service}>
            COMMENT "Installing ${_spark_editor_service} for editor service workflows"
        )
    endif()
endforeach()

install(TARGETS SparkEditor RUNTIME DESTINATION bin COMPONENT runtime)
spark_install_ui_fonts(runtime)

# Visual Studio settings
if(MSVC)
    set_property(TARGET SparkEditor PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    foreach(source ${SPARK_EDITOR_SOURCES})
        get_filename_component(source_path "${source}" DIRECTORY)
        file(RELATIVE_PATH source_relative "${CMAKE_CURRENT_SOURCE_DIR}/Source" "${source_path}")
        string(REPLACE "/" "\\\\" group_path "${source_relative}")

        if(group_path STREQUAL "")
            source_group("Source Files" FILES "${source}")
        else()
            source_group("Source Files\\\\${group_path}" FILES "${source}")
        endif()
    endforeach()

    source_group("Core Systems" REGULAR_EXPRESSION "Source/Core/.*")
    source_group("UI Panels" REGULAR_EXPRESSION "Source/Panels/.*")
    source_group("Scene Management" REGULAR_EXPRESSION "Source/SceneSystem/.*")
    source_group("Asset Management" REGULAR_EXPRESSION "Source/AssetBrowser/.*")
    source_group("Communication" REGULAR_EXPRESSION "Source/Communication/.*")
    source_group("Viewport" REGULAR_EXPRESSION "Source/Viewport/.*")
    source_group("Workflow" REGULAR_EXPRESSION "Source/Workflow/.*")

    set_property(TARGET SparkEditor PROPERTY VS_GLOBAL_KEYWORD "Win32Proj")
    set_property(TARGET SparkEditor PROPERTY VS_GLOBAL_ROOTNAMESPACE "SparkEditor")
    set_property(TARGET SparkEditor PROPERTY VS_GLOBAL_WindowsTargetPlatformVersion "10.0")
endif()

if(TARGET SparkAssetPipelineCore)
    target_link_libraries(SparkEditor PRIVATE SparkAssetPipelineCore)
endif()

message(STATUS "SparkEditor CMake configuration completed successfully!")
if(WIN32)
    message(STATUS "SparkEditor platform: Windows (Win32 + DirectX 11)")
else()
    message(STATUS "SparkEditor platform: Linux (SDL2 + OpenGL 3.3)")
endif()
