cmake_minimum_required(VERSION 3.21)
project(LazyCoder VERSION 0.7.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Concurrent Test DBus)
qt_standard_project_setup(REQUIRES 6.5)

# Sources are globbed while the rewrite grows; the final tree is reviewed and
# pinned to an explicit list in BUILD.md.
file(GLOB_RECURSE LAZYCODER_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/agent/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/ui/*.cpp
)

add_library(lazycoder_core STATIC ${LAZYCODER_SOURCES})
target_include_directories(lazycoder_core PUBLIC src)
target_link_libraries(lazycoder_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::DBus
)
target_compile_options(lazycoder_core PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(lazycoder_core PUBLIC
  LAZYCODER_VERSION="${PROJECT_VERSION}"
  QT_NO_CAST_FROM_ASCII
)

qt_add_resources(lazycoder_core "assets"
  PREFIX "/"
  FILES
    resources/app.png
    resources/qoder-mark.png
    resources/login-art.png
    resources/wallpaper.webp
    resources/empty-discussion.webp
    resources/loading-mark.svg
    resources/logo.svg
    resources/app-icon.svg
)

qt_add_executable(lazycoder src/main.cpp)
target_link_libraries(lazycoder PRIVATE lazycoder_core)
set_target_properties(lazycoder PROPERTIES OUTPUT_NAME lazycoder)

enable_testing()
file(GLOB LAZYCODER_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp)
foreach(test_source ${LAZYCODER_TEST_SOURCES})
  get_filename_component(test_name ${test_source} NAME_WE)
  qt_add_executable(${test_name} ${test_source})
  target_link_libraries(${test_name} PRIVATE lazycoder_core Qt6::Test)
  add_test(NAME ${test_name} COMMAND ${test_name})
  set_tests_properties(${test_name} PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LAZYCODER_USER_DATA=${CMAKE_CURRENT_BINARY_DIR}/test-data/${test_name}"
  )
endforeach()

install(TARGETS lazycoder RUNTIME DESTINATION bin)
install(FILES resources/app.png DESTINATION share/icons/hicolor/512x512/apps RENAME lazycoder.png)
install(FILES resources/app-icon.svg DESTINATION share/icons/hicolor/scalable/apps RENAME lazycoder.svg)
install(FILES packaging/lazycoder.desktop DESTINATION share/applications)
# Relocatable Qt lookup: without this, Debian Qt resolves plugins from the
# compiled-in absolute system path, which does not exist on a clean machine.
install(FILES packaging/qt.conf DESTINATION bin)

# Bundle the Qt runtime into the package so the .deb installs with plain
# `dpkg -i` — no apt Qt packages needed. Libraries land in the standard
# multiarch dir (loader cache finds them; ldconfig trigger runs on
# install), plugins at the location Debian Qt expects, so no qt.conf or
# plugin-path juggling is required.
set(LAZYCODER_BUNDLE_LIBDIR lib/x86_64-linux-gnu)
foreach(qtlib Qt6Core Qt6Gui Qt6Widgets Qt6Network Qt6DBus Qt6Concurrent
              Qt6XcbQpa Qt6WaylandClient Qt6WlShellIntegration
              Qt6EglFSDeviceIntegration)
  set(_qtlib_file "/usr/lib/x86_64-linux-gnu/lib${qtlib}.so.6")
  if(EXISTS "${_qtlib_file}")
    # Resolve symlinks: install(FILES) would otherwise ship a dangling
    # libQt6Core.so.6 -> libQt6Core.so.6.8.2 symlink without the target.
    file(REAL_PATH "${_qtlib_file}" _qtlib_real)
    install(FILES "${_qtlib_real}" DESTINATION ${LAZYCODER_BUNDLE_LIBDIR}
            RENAME "lib${qtlib}.so.6")
  endif()
endforeach()
execute_process(COMMAND qtpaths6 --plugin-dir
                OUTPUT_VARIABLE _qt_plugin_dir
                OUTPUT_STRIP_TRAILING_WHITESPACE)
if(_qt_plugin_dir AND IS_DIRECTORY "${_qt_plugin_dir}")
  install(DIRECTORY "${_qt_plugin_dir}/"
          DESTINATION ${LAZYCODER_BUNDLE_LIBDIR}/qt6/plugins
          PATTERN "qmllint" EXCLUDE
          PATTERN "qmlls" EXCLUDE
          PATTERN "qmltooling" EXCLUDE
          PATTERN "kf6" EXCLUDE)
endif()
set_target_properties(lazycoder PROPERTIES
  INSTALL_RPATH "$ORIGIN/../${LAZYCODER_BUNDLE_LIBDIR}")

# ---------------------------------------------------------------- packaging
set(CPACK_PACKAGE_NAME "lazycoder")
set(CPACK_PACKAGE_VENDOR "LazyCoder")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native agentic coding workspace built with C++ and Qt")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "LazyCoder <lazycoder@localhost>")
set(CPACK_DEBIAN_PACKAGE_SECTION "devel")
# Qt runtime is bundled above; only the C/C++ base runtime is assumed.
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6 (>= 2.38), libstdc++6 (>= 14), libgcc-s1 (>= 3.0)")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
