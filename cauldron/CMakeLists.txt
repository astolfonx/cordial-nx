cmake_minimum_required(VERSION 3.16)
project(cauldron LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(cauldron
    src/main.cpp
    src/nro.cpp
    src/console.cpp
    src/window.cpp
)

target_include_directories(cauldron PRIVATE src)

find_package(SDL2 QUIET)
if(SDL2_FOUND)
    message(STATUS "cauldron: SDL2 found, enabling separate graphics window")
    target_compile_definitions(cauldron PRIVATE CAULDRON_HAS_SDL2=1)
    if(TARGET SDL2::SDL2)
        target_link_libraries(cauldron PRIVATE SDL2::SDL2)
    else()
        target_include_directories(cauldron PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(cauldron PRIVATE ${SDL2_LIBRARIES})
    endif()
else()
    message(STATUS "cauldron: SDL2 not found, building without graphics window backend")
endif()
