/* mbedtls_config.h — what of Mbed TLS the client builds (12 §7.6, §8).
 *
 * TLS 1.2 only, as a client and as a server, with one cipher suite: an
 * ephemeral Diffie-Hellman over P-256, an ECDSA certificate, AES-128-GCM.
 * The certificate is the device's own and self-signed, and the peer's is
 * not verified against any chain: a chain would need a authority, and a
 * household has none. The channel's authenticity is the signed handshake
 * that runs over it (core: hc_handshake), each side signing with its
 * device key the transcript and both certificates; TLS carries
 * confidentiality and integrity, and binds nothing else. What is left
 * out is not built: no TLS 1.3, no DTLS, no session cache or tickets, no
 * renegotiation, no sockets or files of the library's own, no SNI, no
 * debugging or version module. The cryptography is chosen next to this
 * file (psa_crypto_config.h).
 */
#ifndef HC_MBEDTLS_CONFIG_H
#define HC_MBEDTLS_CONFIG_H

#define MBEDTLS_CONFIG_VERSION 0x04000000

#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_SSL_CIPHERSUITES MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
/* the peer's certificate stays in memory: the handshake hashes it */
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE

/* a certificate of the device's own to write once, the peer's to hold */
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CREATE_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_CRT_WRITE_C

/* what an error code says, for the log */
#define MBEDTLS_ERROR_C

#endif /* HC_MBEDTLS_CONFIG_H */
