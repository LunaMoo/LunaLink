cmake_minimum_required(VERSION 3.16)
project(LunaLink VERSION 0.1.0 LANGUAGES C CXX)
add_compile_definitions(LUNALINK_VERSION="${PROJECT_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(LUNALINK_BUILD_APP   "Build the Dear ImGui application" ON)
option(LUNALINK_BUILD_TESTS "Build the protocol tests" ON)
option(LUNALINK_SYSTEM_SDL  "Use an installed SDL2 instead of fetching it" OFF)
set(LUNALINK_GL_API "GL3" CACHE STRING "Renderer API: GL3 (desktop) or GLES3 (Android)")
if(ANDROID)
    set(LUNALINK_GL_API "GLES3" CACHE STRING "" FORCE)
    set(LUNALINK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
endif()

include(FetchContent)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()
# Offline builds: -DFETCHCONTENT_SOURCE_DIR_<NAME>=/path
FetchContent_Declare(nlohmann_json GIT_REPOSITORY https://github.com/nlohmann/json.git GIT_TAG v3.12.0 GIT_SHALLOW TRUE)
set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)
# miniz release archive: one amalgamated miniz.c / miniz.h
if(POLICY CMP0135)  # extracted files get the extraction time (CMake 3.24+)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(miniz URL https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip
    URL_HASH SHA256=ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5)
FetchContent_GetProperties(miniz)
if(NOT miniz_POPULATED)
    FetchContent_Populate(miniz)
endif()
FetchContent_Declare(stb GIT_REPOSITORY https://github.com/nothings/stb.git GIT_TAG 21866938dc8288aec83f31bb02e655a0d3847cd7)
FetchContent_GetProperties(stb)
if(NOT stb_POPULATED)
    FetchContent_Populate(stb)
endif()
# Google's SBC codec (Apache-2.0): decodes the watch's mSBC voice
FetchContent_Declare(libsbc GIT_REPOSITORY https://github.com/google/libsbc.git GIT_TAG 6e505650145c9973d08a0bdd5e5f5e1914305e40)
FetchContent_GetProperties(libsbc)
if(NOT libsbc_POPULATED)
    FetchContent_Populate(libsbc)
endif()
add_library(lunalink_sbc STATIC ${libsbc_SOURCE_DIR}/src/sbc.c ${libsbc_SOURCE_DIR}/src/bits.c)
target_include_directories(lunalink_sbc PUBLIC ${libsbc_SOURCE_DIR}/include)
set_target_properties(lunalink_sbc PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(lunalink_sbc PRIVATE /FI${CMAKE_CURRENT_SOURCE_DIR}/src/core/sbc_msvc.h)
endif()

# ---------------------------------------------------------------- protocol core (no UI, no platform code)
add_library(lunalink_core STATIC
    src/core/frame.cpp
    src/core/d1.cpp
    src/core/iwf.cpp
    src/core/session.cpp src/core/health.cpp
    src/core/music.cpp src/core/ai.cpp src/core/msbc.c src/core/assistant.cpp src/core/weather.cpp src/core/monitor.cpp src/core/extras.cpp src/core/glyphix.cpp src/core/pgf.cpp src/core/maps.cpp src/core/miniapp.cpp
    src/core/third_party.cpp
    ${miniz_SOURCE_DIR}/miniz.c
)
set_target_properties(lunalink_core PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)  # msbc.c includes sbc.h (alignas)
target_include_directories(lunalink_core PUBLIC src/core PRIVATE ${miniz_SOURCE_DIR} ${stb_SOURCE_DIR})
target_link_libraries(lunalink_core PUBLIC nlohmann_json::nlohmann_json lunalink_sbc)
find_package(Threads REQUIRED)
target_link_libraries(lunalink_core PUBLIC Threads::Threads)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(lunalink_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
endif()

if(LUNALINK_BUILD_TESTS)
    enable_testing()
    add_executable(lunalink_tests tests/test_core.cpp)
    target_link_libraries(lunalink_tests PRIVATE lunalink_core)
    add_test(NAME core COMMAND lunalink_tests)
endif()

if(LUNALINK_BUILD_APP)
    include(cmake/app.cmake)
endif()
