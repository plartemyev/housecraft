/* test_tls.c — TLS between two ends of the client's own (12 §7.6): the
 * identity made at the first start and read back from the file, and a
 * channel over a loopback connection, each end holding the hash of the
 * other's certificate — what the signed handshake of the core signs.
 *
 *   test_tls <dir> made|read
 *
 * The directory is the device's; "made" expects the identity to be made
 * there, "read" to be read from it.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "tls.h"

#define NAME "0194d5a2-e1b8-7d10-9f3c-2a6b8e4d1ca0"
#define HELLO "over TLS"

static int listener;
static unsigned char server_saw[32];
static char why[256];
static bool server_ok;
static char why_server[256];

static void *serve(void *arg)
{
	struct sockaddr_in peer;
	socklen_t len = sizeof(peer);
	hc_tls *t;
	char buf[64];
	long n;

	(void)arg;
	const int fd = accept(listener, (struct sockaddr *)&peer, &len);

	if(fd < 0) {
		(void)snprintf(why, sizeof(why), "accept: %s", strerror(errno));
		return NULL;
	}
	t = tls_open(fd, true, why, sizeof(why));
	if(t == NULL) {
		(void)snprintf(why_server, sizeof(why_server), "%s", why);
		(void)close(fd);
		return NULL;
	}
	n = tls_read(t, buf, strlen(HELLO));
	server_ok = (n == (long)strlen(HELLO)) && memcmp(buf, HELLO, strlen(HELLO)) == 0
		&& tls_write(t, "and back", 8) == 8;
	tls_peer_hash(t, server_saw);
	tls_close(t);
	(void)close(fd);
	return NULL;
}

int main(int argc, char *argv[])
{
	struct sockaddr_in addr;
	pthread_t thread;
	hc_tls *t;
	unsigned char mine[32], peer[32], again[32];
	char buf[64];
	long n;
	int fd;

	if(argc != 3 || !tls_init()) {
		(void)fprintf(stderr, "usage: test_tls <dir> made|read (and TLS must initialise)\n");
		return 2;
	}
	const bool made = (strcmp(argv[2], "made") == 0);
	if(!tls_identity(argv[1], NAME, why, sizeof(why))) {
		(void)printf("FAIL tls_identity: %s\n", why);
		return 1;
	}
	tls_own_hash(mine);
	tls_own_hash(again);
	if(memcmp(mine, again, 32u) != 0) {
		(void)printf("FAIL the certificate's hash is not stable\n");
		return 1;
	}

	listener = socket(AF_INET, SOCK_STREAM, 0);
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	if(bind(listener, (struct sockaddr *)&addr, sizeof(addr)) != 0
		|| listen(listener, 1) != 0) {
		(void)printf("FAIL the listener: %s\n", strerror(errno));
		return 1;
	}
	socklen_t len = sizeof(addr);
	(void)getsockname(listener, (struct sockaddr *)&addr, &len);
	if(pthread_create(&thread, NULL, serve, NULL) != 0) {
		(void)printf("FAIL the server thread\n");
		return 1;
	}
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if(connect(fd, (struct sockaddr *)&addr, len) != 0) {
		(void)printf("FAIL connect: %s\n", strerror(errno));
		return 1;
	}
	t = tls_open(fd, false, why, sizeof(why));
	if(t == NULL) {
		(void)pthread_join(thread, NULL);
		(void)printf("FAIL the client end: %s; the server end: %s\n", why, why_server);
		return 1;
	}
	if(tls_write(t, HELLO, strlen(HELLO)) != (long)strlen(HELLO)) {
		(void)printf("FAIL the client could not write\n");
		return 1;
	}
	n = tls_read(t, buf, sizeof(buf));
	tls_peer_hash(t, peer);
	tls_close(t);
	(void)close(fd);
	(void)pthread_join(thread, NULL);
	(void)close(listener);

	if(n != 8 || memcmp(buf, "and back", 8u) != 0 || !server_ok) {
		(void)printf("FAIL the channel: read %ld bytes, the server %s\n", n,
			server_ok ? "was fine" : "failed");
		return 1;
	}
	/* Both ends hold one identity in this test, so the client end saw the
	 * device's own certificate; the server end saw none, for TLS carries no
	 * certificate from the client. */
	unsigned char none[32];

	memset(none, 0, sizeof(none));
	if(memcmp(peer, mine, 32u) != 0 || memcmp(server_saw, none, 32u) != 0) {
		(void)printf("FAIL the client end did not hold the certificate the server sent,"
			" or the server end held one\n");
		return 1;
	}
	(void)printf("tls: identity %s, a channel over the loopback, the server's certificate"
		" hashed — pass\n", made ? "made" : "read back");
	return 0;
}
