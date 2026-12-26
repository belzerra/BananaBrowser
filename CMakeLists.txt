cmake_minimum_required(VERSION 3.16)
project(BananaBrowser LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(GLESV2 REQUIRED glesv2)
pkg_check_modules(EGL REQUIRED egl)
pkg_check_modules(WPE_WEBKIT REQUIRED wpe-webkit-2.0)
pkg_check_modules(WPE_FDO REQUIRED wpebackend-fdo-1.0)
pkg_check_modules(WAYLAND_SERVER REQUIRED wayland-server)
pkg_check_modules(GDK_PIXBUF REQUIRED gdk-pixbuf-2.0)
pkg_check_modules(GBM REQUIRED gbm)

if(EXISTS "/opt/imgui/imgui.cpp")
  set(IMGUI_DIR "/opt/imgui")
else()
  include(FetchContent)
  FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.5
    GIT_SHALLOW    TRUE
  )
  FetchContent_MakeAvailable(imgui)
  set(IMGUI_DIR "${imgui_SOURCE_DIR}")
endif()

add_library(imgui_sdl2 STATIC
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp
  ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui_sdl2 PUBLIC
  ${IMGUI_DIR}
  ${IMGUI_DIR}/backends
  ${SDL2_INCLUDE_DIRS}
)

target_compile_definitions(imgui_sdl2 PUBLIC IMGUI_IMPL_OPENGL_ES2)

add_executable(BananaBrowser
  src/main.cpp
)

target_include_directories(BananaBrowser PRIVATE
  ${SDL2_INCLUDE_DIRS}
  ${GLESV2_INCLUDE_DIRS}
  ${EGL_INCLUDE_DIRS}
  ${WPE_WEBKIT_INCLUDE_DIRS}
  ${WPE_FDO_INCLUDE_DIRS}
  ${WAYLAND_SERVER_INCLUDE_DIRS}
  ${GDK_PIXBUF_INCLUDE_DIRS}
  ${GBM_INCLUDE_DIRS}
)

target_compile_options(BananaBrowser PRIVATE
  ${WPE_WEBKIT_CFLAGS_OTHER}
  ${WPE_FDO_CFLAGS_OTHER}
  -Wall -Wextra -Wno-unused-parameter
  $<$<CONFIG:Release>:-O3 -mtune=cortex-a55 -ffunction-sections -fdata-sections>
)

target_link_options(BananaBrowser PRIVATE
  $<$<CONFIG:Release>:-Wl,--gc-sections>
)

target_link_libraries(BananaBrowser PRIVATE
  imgui_sdl2
  ${SDL2_LIBRARIES}
  ${GLESV2_LIBRARIES}
  ${EGL_LIBRARIES}
  ${WPE_WEBKIT_LIBRARIES}
  ${WPE_FDO_LIBRARIES}
  ${WAYLAND_SERVER_LIBRARIES}
  ${GDK_PIXBUF_LIBRARIES}
  ${GBM_LIBRARIES}
  dl
  pthread
)
