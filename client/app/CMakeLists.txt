# The application itself.
#
# On Android SDLActivity loads libSDL3.so and then libmain.so, whose entry
# point is SDL_main; on the host the same sources build an executable.

set(HC_APP_SOURCES
    src/main.c
    src/screens.c
    src/bridge.c
)

if(ANDROID)
    add_library(main SHARED ${HC_APP_SOURCES})
    set(HC_APP_TARGET main)
else()
    add_executable(housecraft ${HC_APP_SOURCES})
    set(HC_APP_TARGET housecraft)
endif()

target_include_directories(${HC_APP_TARGET} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(${HC_APP_TARGET} PRIVATE hc_flags SDL3::SDL3 lvgl)
if(ANDROID)
    target_link_libraries(main PRIVATE log)
endif()
