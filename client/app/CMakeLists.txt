# The application itself.
#
# On Android SDLActivity loads libSDL3.so and then libmain.so, whose entry
# point is SDL_main; on the host the same sources build an executable.

set(HC_APP_SOURCES
    src/main.c
    src/screens.c
    src/bridge.c
    src/platform.c
    src/store.c
    src/session.c
    src/net.c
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
# The core (13 §2): the codecs, the clocks, the message; with it libsodium.
# jni.c is the door the Java shims come through, so it exists only there.
if(ANDROID)
    target_sources(${HC_APP_TARGET} PRIVATE src/jni.c)
endif()
# POSIX 2008 with the BSD extras, under a strict C23: sockets, ifaddrs,
# getline, clock_gettime, pthreads (glibc hides them without this; bionic
# does not mind).
target_compile_definitions(${HC_APP_TARGET} PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
target_link_libraries(${HC_APP_TARGET} PRIVATE hc_flags SDL3::SDL3 lvgl hc_core)
if(ANDROID)
    target_link_libraries(main PRIVATE log)
endif()
