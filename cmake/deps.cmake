# Pinned third-party sources (tag and commit). ESP-IDF brings its own mbedTLS
# 3.6.8 and cJSON, so the desktop build uses the same mbedTLS release.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

function(pos_dep name repo commit)
  FetchContent_Declare(${name} GIT_REPOSITORY https://github.com/${repo}.git GIT_TAG ${commit} ${ARGN} SOURCE_SUBDIR _none)
  FetchContent_MakeAvailable(${name})
  set(${name}_SOURCE_DIR ${${name}_SOURCE_DIR} PARENT_SCOPE)
endfunction()

pos_dep(lvgl lvgl/lvgl 85aa60d18b3d5e5588d7b247abf90198f07c8a63)        # v9.5.0
pos_dep(cjson DaveGamble/cJSON c859b25da02955fef659d658b8f324b5cde87be3) # v1.7.19
pos_dep(mbedtls Mbed-TLS/mbedtls 82e69999f91126589a28b70dd75b69fbcabe2711) # v3.6.8
pos_dep(sdl2 libsdl-org/SDL 5d249570393f7a37e037abf22cd6012a4cc56a71)    # release-2.32.10

file(GLOB_RECURSE LVGL_SRC CONFIGURE_DEPENDS ${lvgl_SOURCE_DIR}/src/*.c)
add_library(lvgl STATIC ${LVGL_SRC})
target_include_directories(lvgl SYSTEM PUBLIC ${lvgl_SOURCE_DIR})
target_compile_definitions(lvgl PUBLIC LV_KCONFIG_IGNORE LV_CONF_PATH="${CMAKE_SOURCE_DIR}/ui/lv_conf.h")

add_library(cjson STATIC ${cjson_SOURCE_DIR}/cJSON.c)
target_include_directories(cjson SYSTEM PUBLIC ${cjson_SOURCE_DIR})
target_compile_definitions(cjson PRIVATE CJSON_NESTING_LIMIT=32)  # parsing is recursive, stacks on the device are small

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MSVC_STATIC_RUNTIME OFF CACHE BOOL "" FORCE)
add_subdirectory(${mbedtls_SOURCE_DIR} ${CMAKE_BINARY_DIR}/mbedtls EXCLUDE_FROM_ALL)

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory(${sdl2_SOURCE_DIR} ${CMAKE_BINARY_DIR}/sdl2 EXCLUDE_FROM_ALL)

if(MSVC)
  foreach(t lvgl cjson)
    target_compile_options(${t} PRIVATE /W0)
  endforeach()
endif()
