/* hc_vc.c — see hc_vc.h. */

#include "hc_vc.h"

#include <assert.h>
#include <string.h>

void hc_vc_init(hc_vc * vc)
{
	assert(vc != NULL);

	vc->n = 0;
}

const hc_vc_pair *hc_vc_get(const hc_vc * vc, const char * dev)
{
	assert(vc != NULL);
	assert(dev != NULL);

	for(size_t i = 0; i < vc->n; i++) {
		if(strcmp(vc->v[i].dev, dev) == 0) {
			return &vc->v[i];
		}
	}
	return NULL;
}

bool hc_vc_raise(hc_vc * vc, const char * dev, uint64_t seq)
{
	assert(vc != NULL);
	assert(dev != NULL);

	const hc_vc_pair *found = hc_vc_get(vc, dev);
	if(found != NULL) {
		hc_vc_pair *e = &vc->v[(size_t)(found - vc->v)];
		if(seq > e->seq) {
			e->seq = seq;
		}
		return true;
	}
	if(vc->n >= HC_VC_MAX || strlen(dev) >= HC_ID_TEXT) {
		return false;
	}
	hc_vc_pair *e = &vc->v[vc->n];
	memcpy(e->dev, dev, strlen(dev) + 1u);
	e->seq = seq;
	vc->n++;
	return true;
}
