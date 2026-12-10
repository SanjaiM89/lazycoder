cmake_minimum_required(VERSION 3.21)
project(LazyCoder VERSION 0.7.0 LANGUAGES CXX)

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
install(FILES packaging/lazycoder.desktop DESTINATION share/applications)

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
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6widgets6, libqt6network6, libqt6concurrent6")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
