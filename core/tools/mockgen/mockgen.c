/* mockgen.c — the host tool of the mock data generator (14 §2): one
 * profile under one seed, as a file of envelopes, one event a line.
 *
 *   mockgen --profile tiny|week|year|ten-year|merge|search [--seed N] --out FILE
 *
 * The seed defaults to 1. The file is the artifact: folding it is the
 * consumer's move (D57).
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mock.h"

#define SEED_DEFAULT 1u

static void usage(FILE *to)
{
	(void)fprintf(to,
		"usage: mockgen --profile tiny|week|year|ten-year|merge|search [--seed N] --out FILE\n");
}

int main(int argc, char *argv[])
{
	static char buffer[256u * 1024u];
	hc_mock_profile profile = HC_MOCK_PROFILES;
	const char *out = NULL;
	uint64_t seed = SEED_DEFAULT;
	char why[128];
	size_t events = 0;
	FILE *f;

	for(int i = 1; i < argc; i++) {
		if(strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
			profile = hc_mock_profile_of(argv[++i]);
			if(profile == HC_MOCK_PROFILES) {
				(void)fprintf(stderr, "mockgen: no profile named \"%s\"\n", argv[i]);
				return 2;
			}
		}
		else if(strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
			char *end = NULL;

			errno = 0;
			seed = strtoull(argv[++i], &end, 10);
			if(errno != 0 || end == argv[i] || *end != '\0') {
				(void)fprintf(stderr, "mockgen: not a seed: \"%s\"\n", argv[i]);
				return 2;
			}
		}
		else if(strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
			out = argv[++i];
		}
		else {
			usage(stderr);
			return 2;
		}
	}
	if(profile == HC_MOCK_PROFILES || out == NULL) {
		usage(stderr);
		return 2;
	}
	f = fopen(out, "wb");
	if(f == NULL) {
		(void)fprintf(stderr, "mockgen: cannot write %s: %s\n", out, strerror(errno));
		return 1;
	}
	(void)setvbuf(f, buffer, _IOFBF, sizeof(buffer));
	if(!hc_mock_run(profile, seed, f, &events, why, sizeof(why))) {
		(void)fprintf(stderr, "mockgen: stopped after %zu events: %s\n", events, why);
		(void)fclose(f);
		(void)remove(out);
		return 1;
	}
	if(fclose(f) != 0) {
		(void)fprintf(stderr, "mockgen: cannot close %s: %s\n", out, strerror(errno));
		return 1;
	}
	(void)printf("%s: %zu events, seed %llu, generator %u, rules %u\n", hc_mock_name(profile),
		events, (unsigned long long)seed, HC_MOCK_VERSION, HC_MOCK_RULES);
	return 0;
}
