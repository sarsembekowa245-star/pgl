cmake_minimum_required(VERSION 3.16)
project(PGL LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(pgl_backend STATIC src/addons.cpp src/steamcmd.cpp src/workshop.cpp src/workshop_log.cpp)
target_include_directories(pgl_backend PUBLIC src)
target_compile_features(pgl_backend PUBLIC cxx_std_17)
if(WIN32)
    # Public headers include windows.h. Keep its macros out of C++ headers
    # in the backend, launcher, web helper and tests.
    target_compile_definitions(pgl_backend PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
if(MSVC)
    target_compile_options(pgl_backend PUBLIC /utf-8)
endif()

# ------------------------------------------------------------------ desktop UI

option(PGL_BUILD_UI "Build the desktop launcher" ON)
if(PGL_BUILD_UI)
include(FetchContent)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

# The Linux build uses X11; Wayland dependencies are not required.
if(UNIX AND NOT APPLE)
    set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_X11 ON CACHE BOOL "" FORCE)
endif()

FetchContent_Declare(glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(glfw)

FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(imgui)

find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)

if(WIN32)
    enable_language(RC)
    configure_file(assets/pgl.ico "${CMAKE_CURRENT_BINARY_DIR}/pgl.ico" COPYONLY)
    configure_file(assets/pgl.rc "${CMAKE_CURRENT_BINARY_DIR}/pgl.rc" COPYONLY)
endif()

add_executable(pgl_launcher WIN32
    src/main.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)

target_include_directories(pgl_launcher PRIVATE
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends)

target_link_libraries(pgl_launcher PRIVATE
    pgl_backend
    glfw
    OpenGL::GL
    Threads::Threads)
option(PGL_WEB "Build the embedded Workshop browser when Qt 6 WebEngine is available" ON)
if(PGL_WEB)
    if(UNIX)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(WEB QUIET IMPORTED_TARGET Qt6WebEngineWidgets>=6.2)
        endif()
    endif()
    if(NOT TARGET PkgConfig::WEB)
        find_package(Qt6 6.2 COMPONENTS WebEngineWidgets QUIET)
    endif()
    if(TARGET PkgConfig::WEB OR TARGET Qt6::WebEngineWidgets)
        add_executable(pgl_web src/workshop_web.cpp)
        add_dependencies(pgl_launcher pgl_web)
        target_link_libraries(pgl_web PRIVATE pgl_backend)
        if(TARGET PkgConfig::WEB)
            target_link_libraries(pgl_web PRIVATE PkgConfig::WEB)
            pkg_get_variable(QT_BASE Qt6Core prefix)
            pkg_get_variable(QT_ENGINE Qt6WebEngineCore prefix)
            if(EXISTS "${QT_BASE}/lib/qt-6/plugins/platforms/libqxcb.so" AND EXISTS "${QT_ENGINE}/resources")
                target_compile_definitions(pgl_web PRIVATE
                    PGL_QT_PLUGINS="${QT_BASE}/lib/qt-6/plugins" PGL_ENGINE="${QT_ENGINE}")
            endif()
        else()
            target_link_libraries(pgl_web PRIVATE Qt6::WebEngineWidgets)
        endif()
    else()
        message(STATUS "Qt WebEngine missing: Workshop link installation only")
    endif()
endif()

if(UNIX)
    add_custom_command(TARGET pgl_launcher POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts" "$<TARGET_FILE_DIR:pgl_launcher>/fonts")
endif()

if(WIN32)
    target_link_libraries(pgl_launcher PRIVATE shell32)
    target_sources(pgl_launcher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/pgl.rc")
endif()

if(MINGW)
    # Portable exe without MinGW runtime DLLs.
    target_link_options(pgl_launcher PRIVATE -static)
endif()

endif() # PGL_BUILD_UI

# ------------------------------------------------------------------ tests

include(CTest)
if(BUILD_TESTING)
    add_executable(workshop_test tests/workshop_test.cpp)
    target_link_libraries(workshop_test PRIVATE pgl_backend)
    add_test(NAME workshop COMMAND workshop_test)
    add_executable(addons_test tests/addons_test.cpp)
    target_link_libraries(addons_test PRIVATE pgl_backend)
    add_test(NAME addons COMMAND addons_test)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(game_launch_test tests/game_launch_test.cpp)
        target_link_libraries(game_launch_test PRIVATE pgl_backend)
        add_test(NAME game_launch COMMAND game_launch_test)
        add_executable(steamcmd_test tests/steamcmd_test.cpp)
        target_link_libraries(steamcmd_test PRIVATE pgl_backend)
        add_test(NAME steamcmd COMMAND steamcmd_test)
        add_executable(browser_test tests/browser_test.cpp)
        target_link_libraries(browser_test PRIVATE pgl_backend)
        add_test(NAME browser COMMAND browser_test)
    endif()
endif()
