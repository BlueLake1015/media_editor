add_library(XvMedia SHARED
  include/XvMedia/XvCatalog.h
  include/XvMedia/XvExport.h
  include/XvMedia/XvMediaInfo.h
  include/XvMedia/XvPreview.h
  include/XvMedia/XvSettings.h
  include/XvMedia/XvTranscoder.h
  src/XvAudioChain.cpp
  src/XvAudioChain.h
  src/XvCatalog.cpp
  src/XvCatalogTables.h
  src/XvCharset.cpp
  src/XvCharset.h
  src/XvEncoder.cpp
  src/XvEncoder.h
  src/XvFFmpeg.cpp
  src/XvFFmpeg.h
  src/XvGeometry.cpp
  src/XvGeometry.h
  src/XvMuxer.cpp
  src/XvMuxer.h
  src/XvPresets.cpp
  src/XvPreview.cpp
  src/XvQueue.h
  src/XvSource.cpp
  src/XvSource.h
  src/XvTranscoder.cpp
  src/XvVideoChain.cpp
  src/XvVideoChain.h
  src/XvVlcBridge.cpp
  src/XvVlcBridge.h)
add_library(Xv::XvMedia ALIAS XvMedia)
set_target_properties(XvMedia PROPERTIES
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR})
if(WIN32)
  set_target_properties(XvMedia PROPERTIES PREFIX "") # XvMedia.dll with every compiler
endif()
target_compile_definitions(XvMedia PRIVATE XV_MEDIA_BUILD)
target_compile_features(XvMedia PUBLIC cxx_std_20)
target_include_directories(XvMedia PRIVATE src PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>" "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(XvMedia PRIVATE
  FFmpeg::avformat FFmpeg::avfilter FFmpeg::avcodec FFmpeg::swscale FFmpeg::swresample FFmpeg::avutil Threads::Threads)

if(UNIX)
  # Where the linker finds what FFmpeg's own libraries need when it links a program with XvMedia
  get_filename_component(ffmpeg_dir "${FFmpeg_avcodec_LIBRARY}" DIRECTORY)
  target_link_options(XvMedia INTERFACE "$<BUILD_INTERFACE:LINKER:-rpath-link,${ffmpeg_dir}>")
endif()

if(NOT WIN32)
  find_package(Iconv REQUIRED) # old encodings of subtitles; a part of most C libraries
  target_link_libraries(XvMedia PRIVATE Iconv::Iconv)
endif()

if(XV_WITH_LIBVLC)
  find_package(LibVLC 3.0)
  if(NOT LibVLC_FOUND)
    message(FATAL_ERROR "libVLC 3 not found. Linux: install libvlc-dev and vlc-plugin-base. "
      "Windows: set LIBVLC_ROOT to the unpacked vlc-3.0.x-win64.7z of videolan.org. "
      "XV_WITH_LIBVLC=OFF builds a converter that only uses FFmpeg.")
  endif()
  target_link_libraries(XvMedia PRIVATE LibVLC::LibVLC)
  target_compile_definitions(XvMedia PRIVATE XV_HAVE_LIBVLC)
endif()

install(TARGETS XvMedia
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(DIRECTORY include/XvMedia DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
