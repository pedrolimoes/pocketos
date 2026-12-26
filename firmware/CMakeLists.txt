cmake_minimum_required(VERSION 3.16)
# Only the components main needs; keeps the build short.
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# LVGL uses the same configuration file as the simulator.
get_filename_component(POS_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
idf_build_set_property(COMPILE_DEFINITIONS "LV_CONF_PATH=\"${POS_ROOT}/ui/lv_conf.h\"" APPEND)
project(pocketos)
