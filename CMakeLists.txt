cmake_minimum_required(VERSION 3.21)
if(POLICY CMP0144)
  cmake_policy(SET CMP0144 NEW) # FFMPEG_ROOT may be written in capitals
endif()
project(XvMediaEditor VERSION 0.1.0 LANGUAGES C CXX DESCRIPTION "Media file editor and converter for Windows and Linux")

option(XV_BUILD_APP "Build the Qt application (off: only the XvMedia library)" ON)
option(XV_BUILD_TESTS "Build the tests" ON)
option(XV_SYSTEM_FFMPEG "Use the installed FFmpeg even if there is one in deps/" OFF)
option(XV_WITH_LIBVLC "Open with libVLC what FFmpeg cannot: archives, discs, network shares, playlists, ..." ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

list(PREPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(GNUInstallDirs)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
if(NOT WIN32)
  set(CMAKE_INSTALL_RPATH "$ORIGIN:$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
  # RPATH instead of RUNPATH: it is also used for the libraries that FFmpeg's own libraries need
  add_link_options(-Wl,--disable-new-dtags)
endif()

if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive- /wd4251) # 4251: see vs/XvMediaEditor.props
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  add_compile_options(-Wall -Wextra)
endif()

# scripts/fetch_deps.sh puts a current FFmpeg with all encoders there. Without it the
# FFmpeg of the system is used.
if(NOT XV_SYSTEM_FFMPEG AND NOT FFMPEG_ROOT AND NOT DEFINED ENV{FFMPEG_ROOT})
  if(WIN32 AND EXISTS "${PROJECT_SOURCE_DIR}/deps/ffmpeg-win64/include")
    set(FFMPEG_ROOT "${PROJECT_SOURCE_DIR}/deps/ffmpeg-win64")
  elseif(UNIX AND NOT APPLE AND EXISTS "${PROJECT_SOURCE_DIR}/deps/ffmpeg-linux64/include")
    set(FFMPEG_ROOT "${PROJECT_SOURCE_DIR}/deps/ffmpeg-linux64")
  endif()
endif()
if(WIN32 AND NOT LIBVLC_ROOT AND EXISTS "${PROJECT_SOURCE_DIR}/deps/vlc-3.0.24/sdk")
  set(LIBVLC_ROOT "${PROJECT_SOURCE_DIR}/deps/vlc-3.0.24")
endif()

find_package(Threads REQUIRED)
find_package(FFmpeg 6.1 REQUIRED COMPONENTS avcodec avdevice avfilter avformat avutil swresample swscale)

add_subdirectory(media)
if(XV_BUILD_TESTS)
  enable_testing()
endif()
if(XV_BUILD_APP)
  add_subdirectory(app)
endif()
if(XV_BUILD_TESTS)
  add_subdirectory(tests)
endif()
