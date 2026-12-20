# The application itself.
#
# On Android SDLActivity loads libSDL3.so and then libmain.so, whose entry
# point is SDL_main; on the host the same sources build an executable.

set(HC_APP_SOURCES
    src/main.c
    src/screens.c
    src/ui_stock.c
    src/ui_shop.c
    src/ui_money.c
    src/ui_more.c
    src/bridge.c
    src/platform.c
    src/peers.c
    src/tls.c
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
target_link_libraries(${HC_APP_TARGET} PRIVATE hc_flags SDL3::SDL3 lvgl hc_core hc_mbedtls)
if(ANDROID)
    target_link_libraries(main PRIVATE log)
endif()

# On the host, TLS between the two ends of the client's own over a loopback
# connection (12 §7.6), the identity made at the first start and read back:
# the test runs twice on one directory.
if(NOT ANDROID)
    enable_testing()
    add_executable(test_tls ../tests/test_tls.c src/tls.c)
    target_include_directories(test_tls PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(test_tls PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
    target_link_libraries(test_tls PRIVATE hc_flags hc_mbedtls pthread)
    set(HC_TLS_TEST_DIR "${CMAKE_BINARY_DIR}/tmp/tls-test")
    file(MAKE_DIRECTORY "${HC_TLS_TEST_DIR}")
    add_test(NAME tls COMMAND sh -c
        "rm -f '${HC_TLS_TEST_DIR}/tls-identity*' \
         && '$<TARGET_FILE:test_tls>' '${HC_TLS_TEST_DIR}' made \
         && '$<TARGET_FILE:test_tls>' '${HC_TLS_TEST_DIR}' read")
endif()

# On the host, one synchronisation session between two stores over a
# loopback connection — the net thread's session on the real store.
if(NOT ANDROID)
    enable_testing()
    add_executable(test_session ../tests/test_session.c src/session.c src/tls.c src/platform.c)
    target_include_directories(test_session PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(test_session PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
    target_link_libraries(test_session PRIVATE hc_flags hc_core hc_mbedtls pthread)
    set(HC_SESSION_TEST_DIR "${CMAKE_BINARY_DIR}/tmp/session-test")
    file(MAKE_DIRECTORY "${HC_SESSION_TEST_DIR}")
    add_test(NAME session COMMAND test_session "${HC_SESSION_TEST_DIR}")
endif()
