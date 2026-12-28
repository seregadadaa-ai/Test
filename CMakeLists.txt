cmake_minimum_required(VERSION 3.20)
project(MusicPlayer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static MSVC runtime (/MT) so MusicPlayer.exe runs standalone without external VC++ DLLs
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(FetchContent)

# 1. Dear ImGui (pinned stable release with Win32 + DirectX 11 backends)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.5
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

# 2. miniaudio (single-header audio playback, seeking & decoder probing)
FetchContent_Declare(
    miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG 0.11.21
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(miniaudio)

# 3. nlohmann/json (fast JSON library index storage)
set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

# 4. stb (stb_image & stb_image_write for cover decoding & JPEG thumbnails)
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG master
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(stb)

# 5. TagLib (reading & writing audio metadata tags and embedded cover artwork)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ENABLE_STATIC_RUNTIME ON CACHE BOOL "" FORCE)
set(WITH_ZLIB OFF CACHE BOOL "" FORCE)
set(WITH_ASF ON CACHE BOOL "" FORCE)
set(WITH_MP4 ON CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_BINDINGS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    taglib
    GIT_REPOSITORY https://github.com/taglib/taglib.git
    GIT_TAG v1.13.1
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(taglib)

set(IMGUI_SOURCES
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
)

add_executable(MusicPlayer WIN32
    src/main.cpp
    src/AudioEngine.h
    src/AudioEngine.cpp
    src/TextureCache.h
    src/TextureCache.cpp
    src/Library.h
    src/Library.cpp
    src/UI.h
    src/UI.cpp
    src/ArtistPage.h
    src/ArtistPage.cpp
    src/ArtistPhotoService.h
    src/ArtistPhotoService.cpp
    src/TagEditor.h
    src/TagEditor.cpp
    src/StatsPage.h
    src/StatsPage.cpp
    src/DiscographyPage.h
    src/DiscographyPage.cpp
    src/SpekPage.h
    src/SpekPage.cpp
    src/DirectCutPage.h
    src/DirectCutPage.cpp
    src/AchievementIcons.h
    src/Models.h
    ${IMGUI_SOURCES}
)

target_include_directories(MusicPlayer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${imgui_SOURCE_DIR}/misc/cpp
    ${miniaudio_SOURCE_DIR}
    ${stb_SOURCE_DIR}
    ${taglib_SOURCE_DIR}/taglib
    ${taglib_SOURCE_DIR}/taglib/toolkit
    ${taglib_SOURCE_DIR}/taglib/mpeg
    ${taglib_SOURCE_DIR}/taglib/mpeg/id3v2
    ${taglib_SOURCE_DIR}/taglib/mpeg/id3v2/frames
    ${taglib_SOURCE_DIR}/taglib/flac
    ${taglib_SOURCE_DIR}/taglib/mp4
    ${taglib_SOURCE_DIR}/taglib/ogg
    ${taglib_SOURCE_DIR}/taglib/ogg/vorbis
    ${taglib_SOURCE_DIR}/taglib/ogg/opus
    ${taglib_BINARY_DIR}
)

target_compile_definitions(MusicPlayer PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
    TAGLIB_STATIC
)

if(MSVC)
    target_compile_options(MusicPlayer PRIVATE
        /utf-8
        /W3
        /permissive-
        /MP
    )
endif()

target_link_libraries(MusicPlayer PRIVATE
    nlohmann_json::nlohmann_json
    tag
    d3d11
    dxgi
    d3dcompiler
    ole32
    shell32
    comdlg32
    gdi32
    uuid
    winhttp
)

