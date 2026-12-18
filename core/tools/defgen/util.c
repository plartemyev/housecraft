/* util.c — small helpers shared by the generator's parts. */

#include "defgen.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool d_is_ident(const char *s)
{
	size_t i;

	assert(s != NULL);

	if(s[0] == '\0') {
		return false;
	}
	for(i = 0; s[i] != '\0'; i++) {
		if(s[i] == '_') {
			continue;
		}
		if(s[i] >= 'a' && s[i] <= 'z') {
			continue;
		}
		if(i > 0 && s[i] >= '0' && s[i] <= '9') {
			continue;
		}
		return false;
	}
	return true;
}

void d_c_name(const char *type, char *out, size_t size)
{
	size_t i, n = 0;

	assert(type != NULL);
	assert(out != NULL);
	assert(size > 0);

	for(i = 0; type[i] != '\0' && n + 1u < size; i++) {
		out[n++] = (type[i] == '.' || type[i] == '-') ? '_' : type[i];
	}
	out[n] = '\0';
}

char *d_read_file(const char *path, size_t * len_out, char *err, size_t errsz)
{
	FILE *f;
	char *buf;
	size_t cap = 64u * 1024u, len = 0;

	assert(path != NULL);
	assert(len_out != NULL);
	assert(errsz > 0);

	err[0] = '\0';
	f = fopen(path, "rb");
	if(f == NULL) {
		snprintf(err, errsz, "cannot open %s", path);
		return NULL;
	}
	buf = malloc(cap);
	if(buf == NULL) {
		(void)fclose(f);
		snprintf(err, errsz, "out of memory reading %s", path);
		return NULL;
	}
	for(;;) {
		size_t got;
		if(len == cap) {
			char *grown;
			if(cap >= D_FILE_MAX) {
				free(buf);
				(void)fclose(f);
				snprintf(err, errsz, "%s exceeds the %u byte limit",
					path, (unsigned)D_FILE_MAX);
				return NULL;
			}
			cap *= 2u;
			if(cap > D_FILE_MAX) {
				cap = D_FILE_MAX;
			}
			grown = realloc(buf, cap);
			if(grown == NULL) {
				free(buf);
				(void)fclose(f);
				snprintf(err, errsz, "out of memory reading %s",
					path);
				return NULL;
			}
			buf = grown;
		}
		got = fread(buf + len, 1u, cap - len, f);
		len += got;
		if(got == 0) {
			break; /* EOF or error; a short read ends the loop */
		}
	}
	if(ferror(f)) {
		free(buf);
		(void)fclose(f);
		snprintf(err, errsz, "read error on %s", path);
		return NULL;
	}
	(void)fclose(f);
	/* NUL-terminated behind the text: SQL is handed to the engine as text */
	if(len == cap) {
		char *grown = realloc(buf, cap + 1u);
		if(grown == NULL) {
			free(buf);
			snprintf(err, errsz, "out of memory reading %s", path);
			return NULL;
		}
		buf = grown;
	}
	buf[len] = '\0';
	*len_out = len;
	return buf;
}

bool d_write_file(const char *path, const char *data, size_t len, char *err,
	size_t errsz)
{
	FILE *f;

	assert(path != NULL);
	assert(data != NULL || len == 0);
	assert(errsz > 0);

	err[0] = '\0';
	f = fopen(path, "wb");
	if(f == NULL) {
		snprintf(err, errsz, "cannot write %s", path);
		return false;
	}
	if(len > 0 && fwrite(data, 1u, len, f) != len) {
		(void)fclose(f);
		snprintf(err, errsz, "write error on %s", path);
		return false;
	}
	if(fclose(f) != 0) {
		snprintf(err, errsz, "write error on %s", path);
		return false;
	}
	return true;
}
