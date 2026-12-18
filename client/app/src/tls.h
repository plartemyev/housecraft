/* tls.h — TLS between devices (12 §7.6): mbed TLS over a connected socket.
 *
 * One configuration (tls/mbedtls_config.h): TLS 1.2, one cipher suite, and
 * a certificate of the device's own, made at its first start and kept in
 * its state directory, self-signed. No chain verifies the peer's
 * certificate here — a chain would need an authority, and a household has
 * none: the authenticity of a session is the signed handshake of the core
 * (hc_handshake), run over the channel, where each side signs with its
 * device key a transcript that holds the hash of both certificates. This
 * layer gives the channel and those hashes.
 */
#ifndef HC_TLS_H
#define HC_TLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct hc_tls hc_tls;

/* Once, on the thread that uses TLS: the library's random generator. */
bool tls_init(void);

/* The device's certificate and key: read from dir, or made there at the
 * first start (the file "tls-identity"). name goes into the certificate. */
bool tls_identity(const char *dir, const char *name, char *err, size_t errsz);
/* SHA-256 of the device's certificate. */
void tls_own_hash(unsigned char out[32]);

/* TLS over a connected socket, as the client end or the server end. The
 * socket is blocking, with the caller's timeouts; the handshake gives up
 * after ten seconds. tls_close does not close the socket. */
hc_tls *tls_open(int fd, bool server, char *err, size_t errsz);
/* SHA-256 of the certificate the server end presented: on the client end
 * the one it saw, on the server end none — TLS carries no certificate
 * from the client, and the handshake binds the channel on the client's
 * side (hc_handshake.h). */
void tls_peer_hash(hc_tls *t, unsigned char out[32]);
/* What moved; 0 at a closed channel; -1 on a failure, a timeout too. */
long tls_read(hc_tls *t, void *buf, size_t n);
long tls_write(hc_tls *t, const void *buf, size_t n);
void tls_close(hc_tls *t);

#endif /* HC_TLS_H */
