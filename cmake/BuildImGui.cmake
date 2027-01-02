# Builds the `imgui` static library target shared by SparkEditor and SparkLauncher.
# Idempotent: safe to include from multiple subdirs — the target is created at most once.

if(NOT DEFINED IMGUI_INCLUDE_DIR OR NOT IMGUI_INCLUDE_DIR)
    find_path(IMGUI_INCLUDE_DIR
        NAMES imgui.h
        PATHS
            "${CMAKE_SOURCE_DIR}/ThirdParty/imgui"
            "${CMAKE_SOURCE_DIR}/ThirdParty/UI/imgui"
            "${CMAKE_SOURCE_DIR}/External/imgui"
            "${CMAKE_SOURCE_DIR}/Vendor/imgui"
        DOC "Dear ImGui include directory"
        NO_CMAKE_FIND_ROOT_PATH
    )
endif()

# Off Windows the ImGui backends are SDL2 + OpenGL. A build without them (ENABLE_SDL2=OFF and no
# system SDL2, as a headless runtime configures) gets no imgui target instead of a failed
# configure; every consumer checks IMGUI_FOUND (SparkEditor, SparkLauncher, the optional
# SparkInstaller GUI).
set(_IMGUI_BACKEND_AVAILABLE TRUE)
if(IMGUI_INCLUDE_DIR AND NOT TARGET imgui AND NOT WIN32)
    if(NOT TARGET SDL2::SDL2 AND NOT TARGET SDL2)
        find_package(SDL2 QUIET)
    endif()
    find_package(OpenGL QUIET)
    if(NOT (TARGET SDL2::SDL2 OR TARGET SDL2 OR SDL2_FOUND) OR NOT OpenGL_FOUND)
        set(_IMGUI_BACKEND_AVAILABLE FALSE)
        message(STATUS "Dear ImGui: SDL2 or OpenGL not available, so the imgui target is not built")
    endif()
endif()

if(IMGUI_INCLUDE_DIR AND _IMGUI_BACKEND_AVAILABLE)
    if(NOT TARGET imgui)
        message(STATUS "Found Dear ImGui at: ${IMGUI_INCLUDE_DIR}")

        # Optional FreeType rasterizer — produces visibly smoother text than the
        # default stb_truetype rasterizer (matches the SparkEditor hi-fi design).
        # Linux: install libfreetype-dev. Windows/macOS: vcpkg or system freetype.
        option(SPARK_IMGUI_ENABLE_FREETYPE "Enable optional FreeType rasterizer" ON)
        if(SPARK_IMGUI_ENABLE_FREETYPE)
            find_package(Freetype QUIET)
        else()
            set(Freetype_FOUND FALSE)
            message(STATUS "Dear ImGui: FreeType disabled by SPARK_IMGUI_ENABLE_FREETYPE=OFF — falling back to stb_truetype rasterizer")
        endif()
        set(_IMGUI_FREETYPE_SOURCES "")
        if(Freetype_FOUND)
            list(APPEND _IMGUI_FREETYPE_SOURCES
                "${IMGUI_INCLUDE_DIR}/misc/freetype/imgui_freetype.cpp")
            message(STATUS "Dear ImGui: FreeType rasterizer ENABLED (smoother text)")
        else()
            message(STATUS "Dear ImGui: FreeType not found — falling back to stb_truetype rasterizer")
        endif()

        set(_IMGUI_CORE_SOURCES
            "${IMGUI_INCLUDE_DIR}/imgui.cpp"
            "${IMGUI_INCLUDE_DIR}/imgui_demo.cpp"
            "${IMGUI_INCLUDE_DIR}/imgui_draw.cpp"
            "${IMGUI_INCLUDE_DIR}/imgui_tables.cpp"
            "${IMGUI_INCLUDE_DIR}/imgui_widgets.cpp"
            ${_IMGUI_FREETYPE_SOURCES}
        )

        if(WIN32)
            add_library(imgui STATIC
                ${_IMGUI_CORE_SOURCES}
                "${IMGUI_INCLUDE_DIR}/backends/imgui_impl_win32.cpp"
                "${IMGUI_INCLUDE_DIR}/backends/imgui_impl_dx11.cpp"
            )

            target_compile_definitions(imgui PUBLIC
                IMGUI_IMPL_WIN32_DISABLE_GAMEPAD
                IMGUI_IMPL_WIN32_DISABLE_LINKING_XINPUT
            )

            target_link_libraries(imgui PUBLIC
                d3d11 dxgi user32 gdi32 shell32 ole32 oleaut32 uuid comdlg32 advapi32
            )
        else()
            if(NOT TARGET SDL2::SDL2 AND NOT TARGET SDL2)
                find_package(SDL2 REQUIRED)
            endif()
            find_package(OpenGL REQUIRED)

            add_library(imgui STATIC
                ${_IMGUI_CORE_SOURCES}
                "${IMGUI_INCLUDE_DIR}/backends/imgui_impl_sdl2.cpp"
                "${IMGUI_INCLUDE_DIR}/backends/imgui_impl_opengl3.cpp"
            )

            if(TARGET SDL2::SDL2)
                target_link_libraries(imgui PUBLIC SDL2::SDL2)
            elseif(TARGET SDL2)
                target_link_libraries(imgui PUBLIC SDL2)
            else()
                target_include_directories(imgui PUBLIC ${SDL2_INCLUDE_DIRS})
                target_link_libraries(imgui PUBLIC ${SDL2_LIBRARIES})
            endif()

            # ImGui's Linux backend has its own loader. Only the GUI executables
            # that call GL directly need the system GL link dependency.
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                target_link_libraries(imgui PRIVATE ${CMAKE_DL_LIBS})
            else()
                target_link_libraries(imgui PUBLIC OpenGL::GL)
            endif()
        endif()

        target_include_directories(imgui PUBLIC
            "${IMGUI_INCLUDE_DIR}"
            "${IMGUI_INCLUDE_DIR}/backends"
        )

        if(Freetype_FOUND)
            target_compile_definitions(imgui PUBLIC IMGUI_ENABLE_FREETYPE)
            target_link_libraries(imgui PUBLIC Freetype::Freetype)
        endif()

        if(MSVC)
            target_compile_options(imgui PRIVATE /W2)
            target_compile_definitions(imgui PRIVATE
                WIN32_LEAN_AND_MEAN
                NOMINMAX
                _CRT_SECURE_NO_WARNINGS
            )
            set_property(TARGET imgui PROPERTY MSVC_RUNTIME_LIBRARY
                "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        endif()
    endif()

    set(IMGUI_FOUND TRUE)
else()
    set(IMGUI_FOUND FALSE)
endif()
