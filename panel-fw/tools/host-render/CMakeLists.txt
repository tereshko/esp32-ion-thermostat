cmake_minimum_required(VERSION 3.16)
project(panel_fw_host_render LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(PANEL_FW_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(LVGL_DIR "${PANEL_FW_DIR}/.pio/libdeps/panel-fw/lvgl")
if(NOT EXISTS "${LVGL_DIR}/lvgl.h")
  message(FATAL_ERROR
    "LVGL 9.6 was not found at ${LVGL_DIR}. Run a normal panel-fw "
    "PlatformIO build first so libdeps are installed.")
endif()

# Use the firmware's own lv_conf.h, not an LVGL demo configuration.
set(LV_BUILD_CONF_DIR "${PANEL_FW_DIR}/include" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LV_BUILD_INSTALL OFF CACHE BOOL "" FORCE)

add_subdirectory("${LVGL_DIR}" "${CMAKE_BINARY_DIR}/lvgl")

file(GLOB PANEL_FONT_SOURCES CONFIGURE_DEPENDS "${PANEL_FW_DIR}/src/fonts/*.c")
add_executable(panel_host_render
  host_main.cpp
  "${PANEL_FW_DIR}/src/ui.cpp"
  ${PANEL_FONT_SOURCES}
)

target_include_directories(panel_host_render PRIVATE
  "${CMAKE_CURRENT_LIST_DIR}/stubs"
  "${PANEL_FW_DIR}/src"
  "${PANEL_FW_DIR}/include"
  "${LVGL_DIR}"
)
target_compile_definitions(panel_host_render PRIVATE
  LV_CONF_INCLUDE_SIMPLE
  LV_LVGL_H_INCLUDE_SIMPLE
)
target_link_libraries(panel_host_render PRIVATE lvgl png m)
