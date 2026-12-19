/* hc_valid.c — see hc_valid.h. */

#include "hc_valid.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

static bool lower_hex(const char *s, size_t n)
{
	for(size_t i = 0; i < n; i++) {
		char c = s[i];
		if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
			return false;
		}
	}
	return true;
}

static bool digits(const char *s, size_t n)
{
	for(size_t i = 0; i < n; i++) {
		if(s[i] < '0' || s[i] > '9') {
			return false;
		}
	}
	return true;
}

static unsigned num2(const char *s)
{
	return (unsigned)(s[0] - '0') * 10u + (unsigned)(s[1] - '0');
}

static bool leap_year(unsigned y)
{
	return (y % 4u == 0 && y % 100u != 0) || y % 400u == 0;
}

bool hc_valid_uuid7(const char *s)
{
	assert(s != NULL);

	if(strlen(s) != 36u) {
		return false;
	}
	size_t i = 0;
	for(int group = 0; group < 5; group++) {
		static const size_t widths[] = { 8u, 4u, 4u, 4u, 12u };
		size_t w = widths[group];
		if(group > 0) {
			if(s[i] != '-') {
				return false;
			}
			i++;
		}
		if(!lower_hex(s + i, w)) {
			return false;
		}
		if(group == 2 && s[i] != '7') {
			return false; /* version nibble */
		}
		if(group == 3 && s[i] != '8' && s[i] != '9' && s[i] != 'a'
			&& s[i] != 'b') {
			return false; /* variant nibble */
		}
		i += w;
	}
	return s[i] == '\0';
}

bool hc_valid_date(const char *s)
{
	assert(s != NULL);

	if(strlen(s) != 10u || s[4] != '-' || s[7] != '-') {
		return false;
	}
	if(!digits(s, 4u) || !digits(s + 5, 2u) || !digits(s + 8, 2u)) {
		return false;
	}
	unsigned y = (unsigned)((s[0] - '0') * 1000u)
		+ (unsigned)((s[1] - '0') * 100u)
		+ (unsigned)((s[2] - '0') * 10u) + (unsigned)(s[3] - '0');
	unsigned m = num2(s + 5);
	unsigned d = num2(s + 8);
	static const unsigned char mdays[] = {
		31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u
	};
	if(m < 1u || m > 12u || d < 1u) {
		return false;
	}
	unsigned limit = mdays[m - 1u];
	if(m == 2u && leap_year(y)) {
		limit = 29u;
	}
	return d <= limit;
}

bool hc_valid_hlc(const char *s)
{
	assert(s != NULL);

	return strlen(s) == 16u && lower_hex(s, 16u);
}

bool hc_valid_lang(const char *s)
{
	assert(s != NULL);

	if(strlen(s) < 2u
		|| !((s[0] >= 'a' && s[0] <= 'z') && (s[1] >= 'a' && s[1] <= 'z'))) {
		return false;
	}
	if(s[2] == '\0') {
		return true;
	}
	if(s[2] != '-') {
		return false;
	}
	size_t i = 3, n = 0;
	while(s[i] != '\0') {
		char c = s[i];
		bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
			|| (c >= '0' && c <= '9');
		if(!alnum) {
			return false;
		}
		i++;
		n++;
	}
	return n >= 2u && n <= 8u;
}

bool hc_valid_location_code(const char *s)
{
	assert(s != NULL);

	const size_t n = strlen(s);
	if(n < 3u || n > 16u) {
		return false;
	}
	bool digit = false;
	for(size_t i = 0; i < n; i++) {
		const char c = s[i];
		if(c >= '0' && c <= '9') {
			digit = true;
		}
		else if((c >= 'A' && c <= 'Z') || c == '-' || c == '.') {
			continue;
		}
		else {
			return false;
		}
	}
	return digit;
}
