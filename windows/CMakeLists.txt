cmake_minimum_required(VERSION 3.21)

project(Owlshot VERSION 1.0.0 LANGUAGES CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "Owlshot must be built with MSVC (Visual Studio 2022 Build Tools). MinGW is not supported.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT: a single standalone Owlshot.exe with no VC++ redistributable dependency.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_executable(Owlshot WIN32
    src/main.cpp
    src/config.cpp
    src/tray.cpp
    src/hotkeys.cpp
    src/gfx.cpp
    src/icons.cpp
    src/logo.cpp
    src/image_utils.cpp
    src/main_window.cpp
    src/overlay_window.cpp
    src/pin_window.cpp
    src/annotations.cpp
    src/toast_window.cpp
    src/recorder.cpp
    src/recording_bar.cpp
    src/recording_frame.cpp
    src/video_preview_window.cpp
    src/ocr_engine.cpp
    src/ocr_editor_window.cpp
    src/selftest.cpp
    src/emoji_catalog.cpp
    src/updater.cpp
    src/owlshot.rc
    src/app.manifest
)

target_compile_definitions(Owlshot PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
    NTDDI_VERSION=0x0A00000B
)

target_compile_options(Owlshot PRIVATE
    /utf-8
    /W4
    /permissive-
    /EHsc
    /Zc:__cplusplus
    /Zc:preprocessor
    /MP
    $<$<CONFIG:Release>:/O1 /GL /Gy /GS>
    $<$<CONFIG:MinSizeRel>:/O1 /GL /Gy>
)

# shared/emoji_catalog.json is embedded as RCDATA 2 (macOS bundles the same file).
target_include_directories(Owlshot PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../shared)
set_source_files_properties(src/owlshot.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../shared/emoji_catalog.json)

target_link_options(Owlshot PRIVATE
    /MANIFESTUAC:NO   # UAC level comes from src/app.manifest
    /DELAYLOAD:winhttp.dll   # loaded only while an update check / download runs
    /DELAYLOAD:bcrypt.dll    # SHA-256 of a downloaded update only
    $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    $<$<CONFIG:MinSizeRel>:/LTCG /OPT:REF /OPT:ICF>
)

target_link_libraries(Owlshot PRIVATE
    d2d1
    dwrite
    gdiplus
    shlwapi
    ole32
    oleaut32
    shell32
    user32
    gdi32
    comctl32
    dwmapi
    uxtheme
    shcore
    psapi
    advapi32
    uuid
    comdlg32
    windowsapp
    d3d11
    dxgi
    mfplat
    mfreadwrite
    mfuuid
    winhttp
    bcrypt
    delayimp
)

set_target_properties(Owlshot PROPERTIES OUTPUT_NAME "Owlshot")
