cmake_minimum_required(VERSION 3.20)
project(Fwoomp LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(Fwoomp WIN32 main.cpp server.cpp qrcode.cpp app.rc)
target_compile_definitions(Fwoomp PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(Fwoomp PRIVATE user32 gdi32 shell32 ole32 uuid comctl32 dwmapi ws2_32 iphlpapi bcrypt)

if(MSVC)
  target_sources(Fwoomp PRIVATE app.manifest)
  target_compile_options(Fwoomp PRIVATE /W3 /utf-8 /permissive-)
endif()
