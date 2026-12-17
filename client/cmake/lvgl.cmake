# A plain build of the vendored LVGL sources.
#
# LVGL's own CMake would pull in Python at configure time and optional
# dependencies through FetchContent; the library itself is a plain set of
# C files, compiled here directly. ThorVG (C++, vector graphics) is not
# enabled and its sources are excluded.

file(GLOB_RECURSE lvgl_sources
    "${HC_LVGL_DIR}/src/*.c"
)
list(FILTER lvgl_sources EXCLUDE REGEX "\\.cpp$|/libs/thorvg/|/libs/nema_gfx/")

add_library(lvgl STATIC ${lvgl_sources})

target_include_directories(lvgl PUBLIC
    "${HC_LVGL_DIR}/include/lvgl"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)

if(ANDROID)
    target_link_libraries(lvgl PRIVATE log)
endif()
