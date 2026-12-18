/* hc_bundle.h — a bundle: the whole log in one file, encrypted and
 * authenticated under a passphrase (06 §5.5, 06 §7; spike 3, 12 §13.3).
 *
 * A bundle is the transport of last resort, the restore path and the
 * readable backup: a wiped phone takes everything back from one. What is
 * outside the property is encrypted: the key is Argon2id over the
 * passphrase and a random salt, and the content is a stream (XChaCha20 with
 * Poly1305) whose last block carries a final tag — a wrong passphrase, a
 * tampered byte or a truncated file refuses the bundle whole, and nothing
 * of it is applied. The file is ours and private:
 *
 *   0  9 bytes  "HCBUNDLE" and the version, 2
 *   9  16       the salt of the key
 *   25 24       the stream's header
 *   49 …        the stream, in blocks of 64 KiB of clear text and 17 bytes
 *               of tag each; the last block ends with the final tag
 *
 * The clear text is lines: first the head, {"v":2,"events":N,"vc":{…}} —
 * the count, and the clock of what the writer held (06 §5.2) — then the
 * signed envelopes of 02 §10.1, one a line, the JSON of the wire unchanged,
 * in (hlc, dev, seq) order. Imported, they are applied like a message's:
 * each checked whole and verified, kept when its dev:seq is new, folded.
 * A bundle is read twice, the first time only to the final tag: nothing is
 * applied before the whole of it has proved intact.
 */
#ifndef HC_BUNDLE_H
#define HC_BUNDLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hc_store.h"
#include "hc_vc.h"

#define HC_BUNDLE_BLOCK (64u * 1024u) /* clear text in a block */
#define HC_BUNDLE_HEAD_BYTES 49u

typedef struct {
	size_t events; /* the lines of the file */
	hc_vc vc;      /* the clock it names */
} hc_bundle_info;

/* Write the whole log to path (a new file: written beside it, then renamed
 * onto it). The passphrase is any length from one byte up. */
bool hc_bundle_export(hc_store *s, const char *path, const char *passphrase,
	size_t len, hc_bundle_info *info, char *err, size_t errsz);

/* Read a bundle into the store. False — and nothing applied — when the file
 * is not a bundle of this version, the passphrase is wrong, a byte was
 * changed, the end is missing or an event is future-stamped beyond the
 * clock-skew limit relative to now_ms; err says which. */
bool hc_bundle_import(hc_store *s, const char *path, const char *passphrase,
	size_t len, uint64_t now_ms, hc_bundle_info *info, char *err, size_t errsz);

#endif /* HC_BUNDLE_H */
