cmake_minimum_required(VERSION 3.16)
project(GmodWorkshopLauncher LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(GmodWorkshopLauncher WIN32 src/main.cpp)

target_link_libraries(GmodWorkshopLauncher PRIVATE comctl32 shell32 advapi32 user32)

if (MSVC)
    target_compile_options(GmodWorkshopLauncher PRIVATE /utf-8 /W4)
else()
    target_compile_options(GmodWorkshopLauncher PRIVATE -finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()
