/* hc_sync.h — the synchronisation message (06 §5.3) and the event envelope
 * it carries (02 §10.1).
 *
 * A message is the sender's vector clock, the events the receiver lacks by
 * that clock, and whether more remain after this page. With the clock go
 * the ranges it holds above its holes (hc_vc.h), when it has any: an
 * optional member "x", absent from the messages of a replica without
 * holes — they read as they did before. Events travel as
 * their envelopes, verbatim, so what two devices hold is byte-identical
 * and the store needs no re-encoding. A page keeps groups together where
 * they fit and stops at the hard bounds otherwise; a group larger than a
 * message travels as several messages with the same grp (02 §10.2, D61).
 *
 * On arrival an event is checked whole before it is stored: the envelope's
 * keys, their formats, and the payload against the codec its type and
 * version name — a type this build does not know is stored and skipped
 * (02 §10.3), which is what the version is for.
 */
#ifndef HC_SYNC_H
#define HC_SYNC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_hlc.h"
#include "hc_identity.h"
#include "hc_vc.h"

#define HC_SYNC_MAX_EVENTS 2048u
#define HC_SYNC_MAX_BYTES (256u * 1024u) /* one message, pages included */
#define HC_SYNC_TYPE_MAX 63u
#define HC_SYNC_SIG_BYTES 64u
#define HC_SYNC_SIG_TEXT 89u /* 64 bytes base64 and the terminator */

typedef struct {
	const char *json;
	size_t len;
} hc_sync_event;

/* What the envelope of one event says; the payload is kept verbatim. */
typedef struct {
	char dev[HC_ID_TEXT];
	char grp[HC_ID_TEXT]; /* empty when the event has no group */
	char hlc[HC_HLC_TEXT];
	char type[HC_SYNC_TYPE_MAX + 1u];
	int version;
	uint64_t seq;
	const char *payload; /* the "p" object, as text */
	size_t payload_len;
	char sig[HC_SYNC_SIG_TEXT]; /* base64 Ed25519 signature by head->dev */
	char approved_by[HC_ID_TEXT]; /* empty when the envelope does not carry it */
	bool known; /* a codec exists for this type and version */
} hc_event_head;

/* Sign the event with its authoring device's key; fills head->sig. */
bool hc_event_sign(hc_event_head * head, const hc_identity * id);

/* Verify head->sig over the event's semantic fields and payload under pk. */
bool hc_event_verify(const hc_event_head * head,
	const unsigned char pk[HC_IDENTITY_PK]);

/* Write one envelope around a payload, keys in the wire order of 02 §10.1
 * (grp null when head->grp is empty; sig always; approved_by only when it
 * is not). */
bool hc_event_build(hc_buf * out, const hc_event_head * head);

/* Check one envelope; its strings and payload point into the arena. The
 * payload is copied whole, so the arena's chunk must hold the event. */
bool hc_event_check(const char * json, size_t len, hc_arena * a,
	hc_event_head * head);

/* The message {"vc":{…},"x":{…},"events":[…],"more":…} — "x" only when
 * hold says something; false past the bounds. */
bool hc_sync_encode(hc_buf * out, const hc_vc * vc, const hc_hold * hold,
	const hc_sync_event * ev, size_t n, bool more);

typedef struct {
	hc_vc vc;
	hc_hold hold;         /* what the sender holds above its holes */
	hc_sync_event *events; /* n of them, copied into the arena */
	size_t n;
	bool more;
} hc_sync_msg;

/* Parse and check a whole message; anything wrong rejects it whole. The
 * arena serves the message's tree and the verbatim copies of its events
 * (each event is checked in an arena of its own), so its chunk must hold
 * a message's worth — HC_SYNC_MAX_BYTES and a margin — and its budget
 * some multiples of it. */
bool hc_sync_decode(const char * text, size_t len, hc_arena * a,
	hc_sync_msg * msg);

#endif /* HC_SYNC_H */
