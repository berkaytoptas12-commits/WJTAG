# Renders the status screen on a PC: no board needed.
#   cmake -S test/ui -B build/ui -DLVGL_DIR=/path/to/lvgl && cmake --build build/ui
#   ./build/ui/render <output folder>
cmake_minimum_required(VERSION 3.16)
project(status_ui_render C CXX ASM)
set(LVGL_DIR "" CACHE PATH "LVGL v9 source folder")
set(LV_BUILD_CONF_PATH ${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
add_subdirectory(${LVGL_DIR} lvgl EXCLUDE_FROM_ALL)
set(M ${CMAKE_CURRENT_SOURCE_DIR}/../../main)
add_executable(render render.c ${M}/status_ui.c ${M}/fonts/font_tr_14.c
    ${M}/fonts/font_tr_18.c ${M}/fonts/font_tr_30.c)
target_include_directories(render PRIVATE ${M} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(render PRIVATE lvgl)
