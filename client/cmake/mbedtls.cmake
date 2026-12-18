# mbed TLS 4.1.1 (client/third_party/PIN): built from exactly the sources
# our configuration needs — client/app/tls/mbedtls_config.h and
# psa_crypto_config.h — instead of through the library's own build file.
# That file compiles the drivers everest, p256-m and pqcp as well, and they
# are Apache-2.0 only: under D39 they are not built and not linked. It
# leaves ecp_curves_new.c out too, and so does this. Every file built here
# is Apache-2.0 OR GPL-2.0-or-later; the project takes the GPL option.
# With a new tag, compare this list with what the library's own build
# compiles under the same configuration before committing it.
#
# One thread uses TLS (the net thread): the library is built without its
# threading module.

set(HC_MBEDTLS_DIR "${HC_THIRD_PARTY_DIR}/mbedtls")
set(HC_MBEDTLS_PSA "${HC_MBEDTLS_DIR}/tf-psa-crypto")

file(GLOB HC_MBEDTLS_TLS "${HC_MBEDTLS_DIR}/library/*.c")
file(GLOB HC_MBEDTLS_PSA_BUILTIN "${HC_MBEDTLS_PSA}/drivers/builtin/src/*.c")
file(GLOB HC_MBEDTLS_PSA_CORE "${HC_MBEDTLS_PSA}/core/*.c")
file(GLOB HC_MBEDTLS_PSA_REST
    "${HC_MBEDTLS_PSA}/extras/*.c"
    "${HC_MBEDTLS_PSA}/platform/*.c"
    "${HC_MBEDTLS_PSA}/utilities/*.c")
list(REMOVE_ITEM HC_MBEDTLS_PSA_BUILTIN "${HC_MBEDTLS_PSA}/drivers/builtin/src/ecp_curves_new.c")

add_library(hc_mbedtls STATIC
    ${HC_MBEDTLS_TLS}
    ${HC_MBEDTLS_PSA_BUILTIN}
    ${HC_MBEDTLS_PSA_CORE}
    ${HC_MBEDTLS_PSA_REST})
# the library is C99 with its own warnings; ours are for our code (hc_flags)
set_target_properties(hc_mbedtls PROPERTIES C_STANDARD 99)
target_compile_definitions(hc_mbedtls PUBLIC
    "MBEDTLS_CONFIG_FILE=\"${CMAKE_CURRENT_SOURCE_DIR}/app/tls/mbedtls_config.h\""
    "TF_PSA_CRYPTO_CONFIG_FILE=\"${CMAKE_CURRENT_SOURCE_DIR}/app/tls/psa_crypto_config.h\"")
target_include_directories(hc_mbedtls PUBLIC
    "${HC_MBEDTLS_DIR}/include"
    "${HC_MBEDTLS_PSA}/include"
    "${HC_MBEDTLS_PSA}/drivers/builtin/include")
target_include_directories(hc_mbedtls PRIVATE
    "${HC_MBEDTLS_DIR}/library"
    "${HC_MBEDTLS_PSA}/drivers/builtin/src"
    "${HC_MBEDTLS_PSA}/core"
    "${HC_MBEDTLS_PSA}/dispatch"
    "${HC_MBEDTLS_PSA}/extras"
    "${HC_MBEDTLS_PSA}/platform"
    "${HC_MBEDTLS_PSA}/utilities")
# The private headers are reached as mbedtls/private/…: upstream's build
# makes a link for that in its build tree, and so does this — last, that
# mbedtls/build_info.h stays Mbed TLS's and not the crypto library's.
set(HC_MBEDTLS_LINK_DIR "${CMAKE_BINARY_DIR}/mbedtls-include")
file(MAKE_DIRECTORY "${HC_MBEDTLS_LINK_DIR}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink
    "${HC_MBEDTLS_PSA}/include/tf-psa-crypto" "${HC_MBEDTLS_LINK_DIR}/mbedtls"
    RESULT_VARIABLE HC_MBEDTLS_LINK_RESULT)
if(NOT HC_MBEDTLS_LINK_RESULT EQUAL 0)
    message(FATAL_ERROR "cannot link the crypto library's private headers")
endif()
target_include_directories(hc_mbedtls PUBLIC "${HC_MBEDTLS_LINK_DIR}")
