# Dear ImGui application on SDL2 + OpenGL (desktop GL3, Android GLES3). Included from the root CMakeLists.
FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.93.0 GIT_SHALLOW TRUE)
FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
    FetchContent_Populate(imgui)
endif()

if(LUNALINK_SYSTEM_SDL)
    find_package(SDL2 REQUIRED)
else()
    FetchContent_Declare(SDL2 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git GIT_TAG release-2.32.8 GIT_SHALLOW TRUE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    if(ANDROID)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)   # SDLActivity loads libSDL2.so, then libmain.so
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    else()
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
    endif()
    FetchContent_MakeAvailable(SDL2)
endif()

set(APP_SOURCES
    src/app/main.cpp
    src/app/app.cpp
    src/app/companion.cpp
    src/app/watchapps.cpp
    src/app/texture.cpp
    src/app/i18n.cpp
    src/app/platform_android.cpp
    src/app/platform_desktop.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
)

if(ANDROID)
    add_library(main SHARED ${APP_SOURCES})  # SDLActivity loads libmain.so
    set(APP_TARGET main)
    target_link_libraries(main PRIVATE GLESv3 EGL log android)
else()
    add_executable(LunaLink WIN32 ${APP_SOURCES})
    set(APP_TARGET LunaLink)
    target_link_libraries(LunaLink PRIVATE ${CMAKE_DL_LIBS})  # imgui loads desktop GL at runtime
endif()

target_include_directories(${APP_TARGET} PRIVATE src/app ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp)
if(LUNALINK_GL_API STREQUAL "GLES3")
    target_compile_definitions(${APP_TARGET} PRIVATE IMGUI_IMPL_OPENGL_ES3)
endif()
target_link_libraries(${APP_TARGET} PRIVATE lunalink_core)
if(TARGET SDL2::SDL2main)
    target_link_libraries(${APP_TARGET} PRIVATE SDL2::SDL2main)
endif()
if(TARGET SDL2::SDL2-static)
    target_link_libraries(${APP_TARGET} PRIVATE SDL2::SDL2-static)
else()
    target_link_libraries(${APP_TARGET} PRIVATE SDL2::SDL2)
endif()
