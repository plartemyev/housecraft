/* platform.h — what the net code needs from its platform once (13 §2):
 * the clock, a directory for its files, a log line, and the two locks
 * Android keeps — the processor held for a session, the multicast frames
 * let in while the application is in front (12 §7.3). On the host every
 * one of these is plain POSIX and the locks hold nothing.
 */
#ifndef HC_PLATFORM_H
#define HC_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Milliseconds since the epoch; and milliseconds of the monotonic clock
 * since the process started, for intervals. */
uint64_t plat_unix_ms(void);
uint64_t plat_mono_ms(void);

/* Today's calendar date in the device's time zone: YYYY-MM-DD, for the
 * business date of an entry (02 §1). */
void plat_today(char out[11]);

/* Free bytes on the filesystem of the state directory, 0 when unknown. */
uint64_t plat_free_bytes(void);

/* The directory of the spike's state: the key, the device id, the events,
 * the peers. Android: the application's files directory, asked of the
 * bridge. Host: HC_NET_DIR, else tmp/net under the working directory. */
const char *plat_state_dir(void);

/* A log line — logcat on Android, stderr on the host — and the same line
 * in a short ring for the Sync tab. It carries the monotonic time. */
void plat_log(const char *fmt, ...);

/* The ring's lines, oldest first, joined with newlines, into out (a
 * NUL-terminated text of at most cap - 1 bytes); returns its length. */
size_t plat_log_text(char *out, size_t cap);

/* Hold the processor for up to ms milliseconds (a listener woken by a
 * knock, or a session in progress), and let it go earlier. */
void plat_wake_lock(uint32_t ms);
void plat_wake_release(void);

/* Let multicast and broadcast frames in: only while the application is in
 * front (12 §7.3 — nothing is broadcast in a pocket). */
void plat_multicast_lock(bool on);

/* Whether the user has exempted the application from battery
 * optimisation (D45): without it the listener is deaf in doze. */
bool plat_battery_exempt(void);

/* Ask the platform to show its date and time settings: the app cannot set
 * the wall clock itself. On the host this is just a log line. */
void plat_open_time_settings(void);

/* Offer an exported bundle to the share sheet (12 §7.3, 13 §4): Android
 * opens the chooser with a content URI for the file; the host logs it. */
void plat_share_file(const char *path);

/* The daily scheduled backup: Android stores the passphrase in the app's
 * private preferences and the listener's alarm asks the net thread to export
 * into the external folder once a day; the host refuses to enable it. */
bool plat_backup_schedule_set(const char *passphrase, bool on);
bool plat_backup_schedule_enabled(void);

#ifdef __ANDROID__
/* The Java side: called once by NetBridge.start() with the virtual machine
 * and the bridge object. */
void plat_attach(void *java_vm, void *bridge);
const char *android_state_dir(void);
#endif

#endif /* HC_PLATFORM_H */
