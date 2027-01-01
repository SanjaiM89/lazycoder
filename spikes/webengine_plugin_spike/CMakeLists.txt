cmake_minimum_required(VERSION 3.21)
project(LazyCoderWebEngineSpike LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Qt6 6.8.2 EXACT REQUIRED COMPONENTS Core Gui Widgets WebEngineWidgets)

add_subdirectory(plugin)
add_subdirectory(host)
