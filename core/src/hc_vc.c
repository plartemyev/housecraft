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

void hc_hold_init(hc_hold * h)
{
	assert(h != NULL);

	h->n = 0;
}

const hc_hold_dev *hc_hold_get(const hc_hold * h, const char * dev)
{
	assert(h != NULL);
	assert(dev != NULL);

	for(size_t i = 0; i < h->n; i++) {
		if(strcmp(h->d[i].dev, dev) == 0) {
			return &h->d[i];
		}
	}
	return NULL;
}

bool hc_hold_add(hc_hold * h, const char * dev, uint64_t from, uint64_t to)
{
	assert(h != NULL);
	assert(dev != NULL);

	if(to < from) {
		return false;
	}
	hc_hold_dev *d = (hc_hold_dev *)(void *)hc_hold_get(h, dev); /* new here below */
	if(d == NULL) {
		if(h->n >= HC_VC_MAX || strlen(dev) >= HC_ID_TEXT) {
			return false;
		}
		d = &h->d[h->n++];
		memset(d, 0, sizeof(*d));
		memcpy(d->dev, dev, strlen(dev) + 1u);
	}
	if(d->n >= HC_HOLD_RANGES) {
		return false;
	}
	d->r[d->n].from = from;
	d->r[d->n].to = to;
	d->n++;
	return true;
}

bool hc_hold_covers(const hc_hold * h, const char * dev, uint64_t seq)
{
	const hc_hold_dev *d = hc_hold_get(h, dev);

	if(d == NULL) {
		return false;
	}
	for(size_t i = 0; i < d->n; i++) {
		if(seq >= d->r[i].from && seq <= d->r[i].to) {
			return true;
		}
	}
	return false;
}
