# The TPlayer application (wxWidgets; included from CMakeLists.txt).

if(MINGW AND CMAKE_CROSSCOMPILING AND MSYS2_PREFIX)
  # Windows cross build against MSYS2 packages (cmake/mingw-clang64.cmake): MSYS2's wx-config needs cygpath,
  # so the flags are taken from the unpacked tree. Its static wxWidgets (CMakeLists.txt links Windows statically),
  # with the image libraries built into wxWidgets and the Windows libraries its wx-config names
  # (lib/wx/config/msw-unicode-static-*: ldlibs_base, ldlibs_core, ldlibs_gl).
  file(GLOB WX_INCLUDE_DIR LIST_DIRECTORIES true ${MSYS2_PREFIX}/include/wx-3.*)
  list(SORT WX_INCLUDE_DIR)
  list(GET WX_INCLUDE_DIR -1 WX_INCLUDE_DIR)
  string(REGEX MATCH "[0-9]+\\.[0-9]+$" WX_VERSION ${WX_INCLUDE_DIR})
  set(wxWidgets_INCLUDE_DIRS ${MSYS2_PREFIX}/lib/wx/include/msw-unicode-static-${WX_VERSION} ${WX_INCLUDE_DIR})
  set(wxWidgets_DEFINITIONS __WXMSW__)
  set(wxWidgets_LIBRARIES -L${MSYS2_PREFIX}/lib)
  foreach(lib _mswu_gl _mswu_core _baseu png jpeg tiff webp webpdemux sharpyuv zlib regexu)
    list(APPEND wxWidgets_LIBRARIES wx${lib}-${WX_VERSION})
  endforeach()
  list(APPEND wxWidgets_LIBRARIES lzma gdiplus msimg32 comdlg32 winspool winmm shell32 shlwapi comctl32 ole32
    oleaut32 uuid rpcrt4 advapi32 version ws2_32 wininet oleacc uxtheme)
  set(wxWidgets_CXX_FLAGS "")
  message(STATUS "wxWidgets ${WX_VERSION} (MSYS2): ${WX_INCLUDE_DIR}")
elseif(APPLE)
  find_package(wxWidgets 3.2 REQUIRED COMPONENTS gl core base)
else()
  # wxGTK keeps a single instance with wxWidgets IPC over TCP (the net library; Windows uses DDE, macOS Launch Services).
  find_package(wxWidgets 3.2 REQUIRED COMPONENTS gl core net base)
endif()
if(WIN32)
  set(GL_LIBRARY opengl32)
else()
  find_package(OpenGL REQUIRED)
  set(GL_LIBRARY OpenGL::GL)
endif()

set(APP_SOURCES
  src/app/App.cpp
  src/app/Commands.cpp
  src/app/PlayerFrame.cpp
  src/app/VideoCanvas.cpp
  src/app/Overlays.cpp
  src/app/Sidebar.cpp
  src/app/AppWindows.cpp
  src/app/EncodeWindow.cpp
  src/app/Settings.cpp
  src/app/AudioPlayer.cpp
  src/app/AudioLatency.cpp
  src/app/miniaudio.c
)

# The app icon, embedded for the welcome and about windows and the window icons.
set(ICON_CPP ${CMAKE_CURRENT_BINARY_DIR}/AppIconPNG.cpp)
add_custom_command(OUTPUT ${ICON_CPP}
  COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/tplayer-512.png
          -DOUTPUT=${ICON_CPP} -DNAME=kAppIconPNG -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/tplayer-512.png ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
  VERBATIM)
list(APPEND APP_SOURCES ${ICON_CPP})

if(APPLE)
  enable_language(OBJCXX)
  list(APPEND APP_SOURCES src/app/PlatformMac.mm resources/macos/AppIcon.icns)
  set_source_files_properties(resources/macos/AppIcon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_source_files_properties(src/app/PlatformMac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
elseif(WIN32)
  list(APPEND APP_SOURCES src/app/PlatformWin.cpp resources/tplayer.rc)
else()
  pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
  list(APPEND APP_SOURCES src/app/PlatformGtk.cpp)
endif()

add_executable(TPlayer WIN32 MACOSX_BUNDLE ${APP_SOURCES})
target_include_directories(TPlayer PRIVATE src src/app third_party)
# wxWidgets flags for the app only (not the core or tplayer-verify).
target_include_directories(TPlayer SYSTEM PRIVATE ${wxWidgets_INCLUDE_DIRS})
target_compile_definitions(TPlayer PRIVATE ${wxWidgets_DEFINITIONS} $<$<CONFIG:Debug>:${wxWidgets_DEFINITIONS_DEBUG}>)
separate_arguments(WX_CXX_FLAGS UNIX_COMMAND "${wxWidgets_CXX_FLAGS}")
target_compile_options(TPlayer PRIVATE ${WX_CXX_FLAGS})
target_compile_definitions(TPlayer PRIVATE TPLAYER_VERSION="${PROJECT_VERSION}")
target_link_libraries(TPlayer PRIVATE tcore ${wxWidgets_LIBRARIES} ${GL_LIBRARY})

if(APPLE)
  target_link_libraries(TPlayer PRIVATE "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox"
    "-framework AppKit")
  # CMake repeats wx after the static libraries that use it; Apple's linker warns about the repeat.
  target_link_options(TPlayer PRIVATE "LINKER:-no_warn_duplicate_libraries")
  set(TPLAYER_BUNDLE_ID "local.tplayer.TPlayer" CACHE STRING "macOS bundle identifier")
  set_target_properties(TPlayer PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/Info.plist.in
    MACOSX_BUNDLE_GUI_IDENTIFIER ${TPLAYER_BUNDLE_ID}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
elseif(WIN32)
  target_link_libraries(TPlayer PRIVATE winmm ole32 shell32 uuid)
  if(TPLAYER_STATIC_WINDOWS)
    # A map of where its code comes from: scripts/build-windows.sh lists the libraries in THIRD-PARTY.txt from it.
    target_link_options(TPlayer PRIVATE "-Wl,-Xlink=/map:$<TARGET_FILE:TPlayer>.map")
  endif()
else()
  target_link_libraries(TPlayer PRIVATE PkgConfig::GTK3 ${CMAKE_DL_LIBS})
endif()
if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  # One self-contained runtime: no libgcc / libstdc++ DLLs next to the exe.
  target_link_options(TPlayer PRIVATE -static-libgcc -static-libstdc++)
endif()

install(TARGETS TPlayer tplayer-verify
  BUNDLE DESTINATION .
  RUNTIME DESTINATION bin)
