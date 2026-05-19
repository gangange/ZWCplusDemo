cmake_minimum_required(VERSION 3.20)

project(ZWCplusDemo LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

add_library(MessageDll SHARED
    src/MessageDll.cpp
    src/MessageDll.h
)

target_compile_definitions(MessageDll PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    MESSAGE_DLL_EXPORTS
)

target_link_libraries(MessageDll PRIVATE ws2_32)

add_executable(loader
    src/loader.cpp
)

target_compile_definitions(loader PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)
