cmake_minimum_required(VERSION 3.21)
project(LazyCoderWebBackend VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network Gui Concurrent Sql)
find_package(ZLIB REQUIRED)

add_executable(lazycoder-web-backend
  src/main.cpp
  src/httpserver.cpp
  src/httpserver.h
  src/chatproxy.cpp
  src/chatproxy.h
  src/documents.cpp
  src/documents.h
  src/storage.cpp
  src/storage.h
  src/ziputil.cpp
  src/ziputil.h
  src/mcpclient.cpp
  src/mcpclient.h
  src/builtin.cpp
  src/builtin.h
  src/dockersandbox.cpp
  src/dockersandbox.h
)

target_link_libraries(lazycoder-web-backend PRIVATE
  Qt6::Core Qt6::Network Qt6::Gui Qt6::Concurrent Qt6::Sql ZLIB::ZLIB)

if(MSVC)
  target_compile_options(lazycoder-web-backend PRIVATE /W4)
else()
  target_compile_options(lazycoder-web-backend PRIVATE -Wall -Wextra -Wpedantic)
endif()
