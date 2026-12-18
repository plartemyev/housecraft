/* psa_crypto_config.h — the cryptography TF-PSA-Crypto builds for the
 * client (with mbedtls_config.h next to it): what the one cipher suite
 * and the one certificate need, and no more. The random generator is the
 * library's own (HMAC over SHA-256), seeded by the operating system: the
 * getrandom() call where there is one, else the device named below — the
 * baseline telephone's kernel (3.10) has neither the call nor a
 * non-blocking /dev/random, so it is urandom, as libsodium reads it too.
 */
#ifndef HC_PSA_CRYPTO_CONFIG_H
#define HC_PSA_CRYPTO_CONFIG_H

#define TF_PSA_CRYPTO_CONFIG_VERSION 0x01000000

/* the suite: ECDHE and ECDSA over P-256, AES-128-GCM, SHA-256 */
#define PSA_WANT_ALG_ECDH 1
#define PSA_WANT_ALG_ECDSA 1
#define PSA_WANT_ALG_DETERMINISTIC_ECDSA 1
#define PSA_WANT_ALG_GCM 1
#define PSA_WANT_ALG_CTR 1
#define PSA_WANT_ALG_SHA_256 1
#define PSA_WANT_ALG_HMAC 1
#define PSA_WANT_ALG_TLS12_PRF 1
#define PSA_WANT_ECC_SECP_R1_256 1
#define PSA_WANT_KEY_TYPE_AES 1
#define PSA_WANT_KEY_TYPE_ECC_PUBLIC_KEY 1
#define PSA_WANT_KEY_TYPE_ECC_KEY_PAIR_BASIC 1
#define PSA_WANT_KEY_TYPE_ECC_KEY_PAIR_IMPORT 1
#define PSA_WANT_KEY_TYPE_ECC_KEY_PAIR_EXPORT 1
#define PSA_WANT_KEY_TYPE_ECC_KEY_PAIR_GENERATE 1
#define PSA_WANT_KEY_TYPE_HMAC 1
#define PSA_WANT_KEY_TYPE_RAW_DATA 1

#define MBEDTLS_PSA_CRYPTO_C
/* the crypto library's global state is mutex-protected: the host tests run
 * both TLS ends in one process, and no caller has to rely on one thread */
#define MBEDTLS_THREADING_C 1
#define MBEDTLS_THREADING_PTHREAD 1
/* the generator and where it is seeded from: the operating system */
#define MBEDTLS_PSA_BUILTIN_GET_ENTROPY
#define MBEDTLS_HMAC_DRBG_C

/* the certificates: a key of the device's own to make and keep */
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_PK_WRITE_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_PEM_WRITE_C

#define MBEDTLS_PLATFORM_C
/* the arithmetic in the platform's own instructions where the library has
 * them, and its fast P-256: the handshake is the price of every meeting */
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_PLATFORM_DEV_RANDOM "/dev/urandom"
#define MBEDTLS_HAVE_TIME

#endif /* HC_PSA_CRYPTO_CONFIG_H */
