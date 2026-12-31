set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)

# Everything except main(), shared with the tests
add_library(XvMediaEditorUi STATIC
  src/EditPanel.cpp src/EditPanel.h
  src/EncodingPanel.cpp src/EncodingPanel.h
  src/Icons.cpp src/Icons.h
  src/JobRunner.cpp src/JobRunner.h
  src/MainWindow.cpp src/MainWindow.h
  src/MediaLoader.cpp src/MediaLoader.h
  src/PresetPanel.cpp src/PresetPanel.h
  src/PreviewCanvas.cpp src/PreviewCanvas.h
  src/PreviewPanel.cpp src/PreviewPanel.h
  src/RecordDialog.cpp src/RecordDialog.h
  src/SettingsStore.cpp src/SettingsStore.h
  src/SourceList.cpp src/SourceList.h
  src/Theme.cpp src/Theme.h
  src/TracksPanel.cpp src/TracksPanel.h)
target_include_directories(XvMediaEditorUi PUBLIC src)
target_link_libraries(XvMediaEditorUi PUBLIC XvMedia Qt6::Core Qt6::Gui Qt6::Widgets Threads::Threads)

# Draws the icon files from the same code as the icon in the window
if(NOT CMAKE_CROSSCOMPILING AND NOT WIN32)
  add_executable(make_icons EXCLUDE_FROM_ALL resources/make_icons.cpp)
  target_link_libraries(make_icons PRIVATE XvMediaEditorUi)
endif()

add_executable(XvMediaEditor src/main.cpp resources/app.qrc)
target_link_libraries(XvMediaEditor PRIVATE XvMediaEditorUi)
target_compile_definitions(XvMediaEditor PRIVATE "XV_VERSION=\"${PROJECT_VERSION}\"")
if(WIN32)
  set_target_properties(XvMediaEditor PROPERTIES WIN32_EXECUTABLE ON)
  target_sources(XvMediaEditor PRIVATE resources/xvmediaeditor.rc)
  if(MSVC)
    target_link_options(XvMediaEditor PRIVATE /MANIFEST:NO) # comes from the .rc file
  endif()
else()
  install(FILES resources/xvmediaeditor.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
  install(FILES resources/xvmediaeditor.png DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")
endif()
install(TARGETS XvMediaEditor RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
