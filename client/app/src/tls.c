/* tls.c — see tls.h. mbed TLS 4.1.1 (client/third_party/PIN), under the
 * GPL option, built from client/cmake/mbedtls.cmake. */

#include "tls.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <mbedtls/error.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#define TLS_IDENTITY_FILE "tls-identity"
#define TLS_MAGIC "HCTLSKEY"
#define TLS_MAGIC_LEN 8u
#define TLS_VERSION 1u
#define TLS_KEY_MAX 256u   /* a P-256 pair as PSA exports it */
#define TLS_CERT_MAX 2048u /* a self-signed certificate, in DER */
#define TLS_FILE_MAX (TLS_MAGIC_LEN + 1u + 2u + TLS_KEY_MAX + 4u + TLS_CERT_MAX)
#define TLS_HANDSHAKE_MS 10000
#define TLS_YEARS_VALID 30

struct hc_tls {
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config conf;
	int fd;
};

/* The device's certificate and key, as long as the process lives. */
static struct {
	mbedtls_x509_crt cert;
	mbedtls_pk_context key;
	mbedtls_svc_key_id_t key_id;
	unsigned char hash[32];
	bool ready;
} own;

static bool fail(char *err, size_t errsz, const char *what, int code)
{
	char text[160];

	if(code != 0) {
		mbedtls_strerror(code, text, sizeof(text));
		(void)snprintf(err, errsz, "%s: %s (0x%04X)", what, text, (unsigned)-code);
	}
	else {
		(void)snprintf(err, errsz, "%s", what);
	}
	return false;
}

static void sha256(const unsigned char *data, size_t len, unsigned char out[32])
{
	size_t n = 0;

	(void)psa_hash_compute(PSA_ALG_SHA_256, data, len, out, 32u, &n);
}

bool tls_init(void)
{
	return psa_crypto_init() == PSA_SUCCESS;
}

/* The key's attributes: a P-256 pair that signs with the ECDSA the
 * library uses for TLS and certificates (MBEDTLS_PK_ALG_ECDSA), and may be exported —
 * once, to be kept. */
static psa_key_attributes_t key_attributes(bool exportable)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;

	psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&a, 256u);
	psa_set_key_algorithm(&a, MBEDTLS_PK_ALG_ECDSA(PSA_ALG_ANY_HASH));
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH
		| (exportable ? PSA_KEY_USAGE_EXPORT : 0u));
	return a;
}

/* ─────────────────────────── the identity ─────────────────────────── */

/* The file: the magic, the version, the key's length, the key, the
 * certificate's length, the certificate. */
#define TLS_HEAD (TLS_MAGIC_LEN + 1u + 2u)
#define TLS_CERT_AT (TLS_HEAD + TLS_KEY_MAX)

static void put_len(unsigned char *p, size_t n, size_t bytes)
{
	for(size_t i = 0; i < bytes; i++) {
		p[bytes - 1u - i] = (unsigned char)(n >> (8 * i));
	}
}

static size_t get_len(const unsigned char *p, size_t bytes)
{
	size_t n = 0;

	for(size_t i = 0; i < bytes; i++) {
		n = (n << 8) | p[i];
	}
	return n;
}

/* The file's bytes, or -1 when it is not there. */
static long read_file(const char *path, unsigned char *buf, size_t cap)
{
	FILE *f = fopen(path, "rb");
	long len = -1;

	if(f == NULL) {
		return -1;
	}
	const size_t n = fread(buf, 1, cap, f);
	if(fgetc(f) == EOF) {
		len = (long)n;
	}
	(void)fclose(f);
	return len;
}

/* A new file written beside it, then renamed onto it. */
static bool write_file(const char *path, const unsigned char *buf, size_t len,
	char *err, size_t errsz)
{
	char tmp[608];
	bool ok;

	(void)snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "wb");

	if(f == NULL) {
		return fail(err, errsz, "cannot write the TLS identity", 0);
	}
	ok = fwrite(buf, 1, len, f) == len && fflush(f) == 0;
	if(ok) ok = fchmod(fileno(f), 0600) == 0;
	if(ok) ok = fsync(fileno(f)) == 0;
	if(fclose(f) != 0) {
		ok = false;
	}
	if(ok && rename(tmp, path) != 0) {
		ok = false;
	}
	if(!ok) {
		(void)remove(tmp);
		return fail(err, errsz, "cannot keep the TLS identity", 0);
	}
	return true;
}
/* The certificate — self-signed, the name in it, thirty years — in DER at
 * the end of the buffer: its length, or a negative code. */
static int make_cert(const char *name, unsigned char *der, size_t cap)
{
	mbedtls_x509write_cert crt;
	unsigned char serial[16];
	char subject[64], from[16], to[16];
	time_t now = time(NULL);
	struct tm utc;
	int n;

	if(now == (time_t)-1 || psa_generate_random(serial, sizeof(serial)) != PSA_SUCCESS) {
		return MBEDTLS_ERR_X509_BAD_INPUT_DATA;
	}
	gmtime_r(&now, &utc);
	(void)strftime(from, sizeof(from), "%Y%m%d%H%M%S", &utc);
	now += (time_t)TLS_YEARS_VALID * 365 * 86400;
	gmtime_r(&now, &utc);
	(void)strftime(to, sizeof(to), "%Y%m%d%H%M%S", &utc);
	(void)snprintf(subject, sizeof(subject), "CN=%s", name);
	mbedtls_x509write_crt_init(&crt);
	mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
	n = 0;
	if(n == 0) {
		n = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial));
	}
	if(n == 0) {
		n = mbedtls_x509write_crt_set_validity(&crt, from, to);
	}
	if(n == 0) {
		n = mbedtls_x509write_crt_set_subject_name(&crt, subject);
	}
	if(n == 0) {
		n = mbedtls_x509write_crt_set_issuer_name(&crt, subject);
	}
	if(n == 0) {
		n = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
	}
	if(n == 0) {
		mbedtls_x509write_crt_set_subject_key(&crt, &own.key);
		mbedtls_x509write_crt_set_issuer_key(&crt, &own.key);
		mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
		n = mbedtls_x509write_crt_der(&crt, der, cap);
	}
	mbedtls_x509write_crt_free(&crt);
	return n;
}

/* The key in the library from its bytes, and wrapped for the certificate. */
static int wrap_key(const unsigned char *key, size_t len)
{
	const psa_key_attributes_t attrs = key_attributes(false);

	if(psa_import_key(&attrs, key, len, &own.key_id) != PSA_SUCCESS) {
		return MBEDTLS_ERR_PK_BAD_INPUT_DATA;
	}
	return mbedtls_pk_wrap_psa(&own.key, own.key_id);
}

bool tls_identity(const char *dir, const char *name, char *err, size_t errsz)
{
	static unsigned char file[TLS_FILE_MAX];
	unsigned char *key = file + TLS_HEAD, *cert = file + TLS_CERT_AT;
	size_t key_len, cert_len;
	psa_key_attributes_t attrs;
	char path[600];
	long len;
	int n;

	if(own.ready) {
		return true;
	}
	mbedtls_x509_crt_init(&own.cert);
	mbedtls_pk_init(&own.key);
	own.key_id = MBEDTLS_SVC_KEY_ID_INIT;
	(void)snprintf(path, sizeof(path), "%s/" TLS_IDENTITY_FILE, dir);
	len = read_file(path, file, sizeof(file));
	if(len < 0) {
		/* the first start: a key, its certificate, and both kept */
		attrs = key_attributes(true);
		if(psa_generate_key(&attrs, &own.key_id) != PSA_SUCCESS
			|| psa_export_key(own.key_id, key, TLS_KEY_MAX, &key_len) != PSA_SUCCESS) {
			return fail(err, errsz, "cannot make the TLS key", 0);
		}
		n = mbedtls_pk_wrap_psa(&own.key, own.key_id);
		if(n == 0) {
			n = make_cert(name, cert, TLS_CERT_MAX);
		}
		if(n < 0) {
			return fail(err, errsz, "cannot make the TLS certificate", n);
		}
		cert_len = (size_t)n;
		/* the library writes the certificate at the end of the buffer */
		memmove(cert, cert + TLS_CERT_MAX - cert_len, cert_len);
		memcpy(file, TLS_MAGIC, TLS_MAGIC_LEN);
		file[TLS_MAGIC_LEN] = TLS_VERSION;
		put_len(file + TLS_MAGIC_LEN + 1u, key_len, 2u);
		put_len(cert - 4u, cert_len, 4u);
		if(!write_file(path, file, TLS_CERT_AT + cert_len, err, errsz)) {
			return false;
		}
	}
	else {
		if(len < (long)TLS_CERT_AT || memcmp(file, TLS_MAGIC, TLS_MAGIC_LEN) != 0
			|| file[TLS_MAGIC_LEN] != TLS_VERSION) {
			return fail(err, errsz, "the TLS identity file is not one of ours", 0);
		}
		key_len = get_len(file + TLS_MAGIC_LEN + 1u, 2u);
		cert_len = get_len(cert - 4u, 4u);
		if(key_len == 0 || key_len > TLS_KEY_MAX || cert_len == 0
			|| cert_len > TLS_CERT_MAX || TLS_CERT_AT + cert_len != (size_t)len) {
			return fail(err, errsz, "the TLS identity file is not whole", 0);
		}
		n = wrap_key(key, key_len);
		if(n != 0) {
			return fail(err, errsz, "cannot read the TLS key", n);
		}
	}
	n = mbedtls_x509_crt_parse_der(&own.cert, cert, cert_len);
	if(n != 0) {
		return fail(err, errsz, "cannot read the TLS certificate", n);
	}
	sha256(own.cert.raw.p, own.cert.raw.len, own.hash);
	own.ready = true;
	return true;
}

void tls_own_hash(unsigned char out[32])
{
	memcpy(out, own.hash, 32u);
}

/* ─────────────────────────── the channel ─────────────────────────── */

/* The socket is blocking with a timeout of its own: a timed-out call is
 * "again" to the library, anything else a failure. */
static int send_cb(void *p, const unsigned char *buf, size_t len)
{
	const int fd = *(const int *)p;
	const ssize_t n = send(fd, buf, len, MSG_NOSIGNAL);

	if(n < 0) {
		return (errno == EAGAIN || errno == EWOULDBLOCK) ? MBEDTLS_ERR_SSL_WANT_WRITE
			: MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	return (int)n;
}

static int recv_cb(void *p, unsigned char *buf, size_t len)
{
	const int fd = *(const int *)p;
	const ssize_t n = recv(fd, buf, len, 0);

	if(n < 0) {
		return (errno == EAGAIN || errno == EWOULDBLOCK) ? MBEDTLS_ERR_SSL_WANT_READ
			: MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	return (n == 0) ? MBEDTLS_ERR_SSL_CONN_EOF : (int)n;
}

static long long now_ms(void)
{
	struct timespec ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

hc_tls *tls_open(int fd, bool server, char *err, size_t errsz)
{
	hc_tls *t = calloc(1, sizeof(*t));
	const long long deadline = now_ms() + TLS_HANDSHAKE_MS;
	int n;

	if(t == NULL) {
		(void)snprintf(err, errsz, "out of memory");
		return NULL;
	}
	if(!own.ready) {
		(void)snprintf(err, errsz, "no TLS identity was loaded");
		free(t);
		return NULL;
	}
	mbedtls_ssl_init(&t->ssl);
	mbedtls_ssl_config_init(&t->conf);
	t->fd = fd;
	n = mbedtls_ssl_config_defaults(&t->conf, server ? MBEDTLS_SSL_IS_SERVER
		: MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
	if(n == 0) {
		/* no chain verifies the peer: the signed handshake does (tls.h) */
		mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_NONE);
		n = mbedtls_ssl_conf_own_cert(&t->conf, &own.cert, &own.key);
	}
	if(n == 0) {
		n = mbedtls_ssl_setup(&t->ssl, &t->conf);
	}
	if(n == 0 && !server) {
		n = mbedtls_ssl_set_hostname(&t->ssl, "housecraft");
	}
	if(n == 0) {
		mbedtls_ssl_set_bio(&t->ssl, &t->fd, send_cb, recv_cb, NULL);
		while((n = mbedtls_ssl_handshake(&t->ssl)) != 0) {
			if((n != MBEDTLS_ERR_SSL_WANT_READ && n != MBEDTLS_ERR_SSL_WANT_WRITE)
				|| now_ms() > deadline) {
				break;
			}
		}
	}
	if(n != 0) {
		(void)fail(err, errsz, "the TLS handshake", n);
		mbedtls_ssl_free(&t->ssl);
		mbedtls_ssl_config_free(&t->conf);
		free(t);
		return NULL;
	}
	return t;
}

void tls_peer_hash(hc_tls *t, unsigned char out[32])
{
	const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&t->ssl);

	memset(out, 0, 32u);
	if(peer != NULL) {
		sha256(peer->raw.p, peer->raw.len, out);
	}
}

long tls_read(hc_tls *t, void *buf, size_t n)
{
	const int r = mbedtls_ssl_read(&t->ssl, buf, n);

	return (r >= 0) ? r : -1;
}

long tls_write(hc_tls *t, const void *buf, size_t n)
{
	const int r = mbedtls_ssl_write(&t->ssl, buf, n);

	return (r >= 0) ? r : -1;
}

void tls_close(hc_tls *t)
{
	if(t == NULL) {
		return;
	}
	(void)mbedtls_ssl_close_notify(&t->ssl);
	mbedtls_ssl_free(&t->ssl);
	mbedtls_ssl_config_free(&t->conf);
	free(t);
}
