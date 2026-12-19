/* platform.c — see platform.h. On Android the locks and the directory
 * live in Java (org.housecraft.client.NetBridge), reached through JNI by
 * the thread that needs them; on the host there is nothing to hold.
 */

#include "platform.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/statvfs.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <jni.h>
#endif

#define LOG_RING_LINES 40u
#define LOG_LINE_BYTES 192u

static char ring[LOG_RING_LINES][LOG_LINE_BYTES];
static size_t ring_next; /* the line the next entry overwrites */
static pthread_mutex_t log_mu = PTHREAD_MUTEX_INITIALIZER;
static struct timespec started;
static pthread_once_t started_once = PTHREAD_ONCE_INIT;

static void started_init(void)
{
    (void)clock_gettime(CLOCK_MONOTONIC, &started);
}

uint64_t plat_unix_ms(void)
{
    struct timespec ts;
    if(clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

uint64_t plat_mono_ms(void)
{
    struct timespec ts;
    (void)pthread_once(&started_once, started_init);
    if(clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    uint64_t now = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
    uint64_t t0 = (uint64_t)started.tv_sec * 1000u + (uint64_t)started.tv_nsec / 1000000u;
    return now - t0;
}

void plat_today(char out[11])
{
    time_t now = time(NULL);
    struct tm tm;

    if(now == (time_t)-1 || localtime_r(&now, &tm) == NULL
        || strftime(out, 11, "%Y-%m-%d", &tm) != 10) {
        (void)snprintf(out, 11, "0000-00-00");
    }
}

uint64_t plat_free_bytes(void)
{
    struct statvfs vfs;

    if(statvfs(plat_state_dir(), &vfs) != 0) return 0;
    return (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
}

const char *plat_state_dir(void)
{
#ifdef __ANDROID__
    return android_state_dir();
#else
    const char *dir = getenv("HC_NET_DIR");
    if(dir != NULL && dir[0] != '\0') return dir;
    return "tmp/net";
#endif
}

void plat_log(const char *fmt, ...)
{
    char body[LOG_LINE_BYTES - 24u]; /* the time prefix takes at most 15 */
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);

    pthread_mutex_lock(&log_mu);
    char *line = ring[ring_next];
    uint64_t ms = plat_mono_ms();
    (void)snprintf(line, LOG_LINE_BYTES, "[%8llu.%03llu] %s",
                   (unsigned long long)(ms / 1000u), (unsigned long long)(ms % 1000u), body);
    ring_next = (ring_next + 1u) % LOG_RING_LINES;
#ifdef __ANDROID__
    (void)__android_log_print(ANDROID_LOG_INFO, "housecraft", "%s", line);
#else
    (void)fprintf(stderr, "%s\n", line);
    (void)fflush(stderr);
#endif
    pthread_mutex_unlock(&log_mu);
}

size_t plat_log_text(char *out, size_t cap)
{
    size_t used = 0;
    if(cap == 0) return 0;
    out[0] = '\0';
    pthread_mutex_lock(&log_mu);
    for(size_t i = 0; i < LOG_RING_LINES; i++) {
        const char *line = ring[(ring_next + i) % LOG_RING_LINES];
        if(line[0] == '\0') continue;
        size_t len = strlen(line);
        if(used + len + 2u >= cap) break;
        memcpy(out + used, line, len);
        used += len;
        out[used++] = '\n';
    }
    pthread_mutex_unlock(&log_mu);
    out[used] = '\0';
    return used;
}

#ifdef __ANDROID__

/* ---- the Java bridge: one object given by NetBridge.start() ---- */

static JavaVM *vm;
static jobject bridge;      /* a global reference, never released: one bridge per process */
static jmethodID mid_wake, mid_mcast, mid_dir, mid_exempt, mid_time;
static jmethodID mid_share, mid_sched_set, mid_sched_on;

/* The JNIEnv of the calling thread: threads Android did not create attach
 * for the call and detach after it. */
static bool thread_env(JNIEnv **env, bool *attached)
{
    *attached = false;
    *env = NULL;
    jint rc = (*vm)->GetEnv(vm, (void **)env, JNI_VERSION_1_6);
    if(rc == JNI_OK) {
        return true;
    }
    if(rc != JNI_EDETACHED || (*vm)->AttachCurrentThread(vm, env, NULL) != JNI_OK) {
        return false;
    }
    *attached = true;
    return true;
}

void plat_attach(void *java_vm, void *obj)
{
    if(vm != NULL) return; /* already attached: the service and the activity share one */
    JNIEnv *env = NULL;
    bool attached = false;
    vm = (JavaVM *)java_vm;
    if(!thread_env(&env, &attached)) {
        vm = NULL;
        return;
    }
    bridge = (*env)->NewGlobalRef(env, (jobject)obj);
    jclass cls = (*env)->GetObjectClass(env, bridge);
    mid_wake = (*env)->GetMethodID(env, cls, "wakeLock", "(ZI)V");
    mid_mcast = (*env)->GetMethodID(env, cls, "multicastLock", "(Z)V");
    mid_dir = (*env)->GetMethodID(env, cls, "filesDir", "()Ljava/lang/String;");
    mid_exempt = (*env)->GetMethodID(env, cls, "batteryExempt", "()Z");
    mid_time = (*env)->GetMethodID(env, cls, "openTimeSettings", "()V");
    mid_share = (*env)->GetMethodID(env, cls, "shareFile", "(Ljava/lang/String;)V");
    mid_sched_set = (*env)->GetMethodID(env, cls, "setScheduledBackup", "(Ljava/lang/String;Z)Z");
    mid_sched_on = (*env)->GetMethodID(env, cls, "scheduledBackupEnabled", "()Z");
    (*env)->DeleteLocalRef(env, cls);
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
}

const char *android_state_dir(void)
{
    static char dir[256];
    if(vm == NULL || bridge == NULL || mid_dir == NULL) return NULL;
    JNIEnv *env = NULL;
    bool attached = false;
    if(!thread_env(&env, &attached)) return NULL;
    jstring jdir = (jstring)(*env)->CallObjectMethod(env, bridge, mid_dir);
    if((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        jdir = NULL;
    }
    if(jdir != NULL) {
        const char *utf = (*env)->GetStringUTFChars(env, jdir, NULL);
        if(utf != NULL) {
            (void)snprintf(dir, sizeof(dir), "%s", utf);
            (*env)->ReleaseStringUTFChars(env, jdir, utf);
        }
    }
    if(jdir != NULL) (*env)->DeleteLocalRef(env, jdir);
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
    return dir;
}

bool plat_battery_exempt(void)
{
    if(bridge == NULL || mid_exempt == NULL) return false;
    JNIEnv *env = NULL;
    bool attached = false;
    if(!thread_env(&env, &attached)) return false;
    jboolean exempt = (*env)->CallBooleanMethod(env, bridge, mid_exempt);
    if((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        exempt = JNI_FALSE;
    }
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
    return exempt == JNI_TRUE;
}

/* Call the bridge's void method of the given signature. */
static void bridge_call(jmethodID mid, bool on, int ms)
{
    JNIEnv *env = NULL;
    bool attached = false;
    if(mid == NULL || bridge == NULL || !thread_env(&env, &attached)) return;
    (*env)->CallVoidMethod(env, bridge, mid, (jboolean)(on ? JNI_TRUE : JNI_FALSE), (jint)ms);
    if((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
}

void plat_wake_lock(uint32_t ms)
{
    bridge_call(mid_wake, true, (int)ms);
}

void plat_wake_release(void)
{
    bridge_call(mid_wake, false, 0);
}

void plat_multicast_lock(bool on)
{
    bridge_call(mid_mcast, on, 0);
}

void plat_open_time_settings(void)
{
    JNIEnv *env = NULL;
    bool attached = false;
    if(vm == NULL || bridge == NULL || mid_time == NULL || !thread_env(&env, &attached)) {
        return;
    }
    (*env)->CallVoidMethod(env, bridge, mid_time);
    if((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
}

void plat_share_file(const char *path)
{
    JNIEnv *env = NULL;
    bool attached = false;
    if(path == NULL || vm == NULL || bridge == NULL || mid_share == NULL
        || !thread_env(&env, &attached)) {
        return;
    }
    jstring jpath = (*env)->NewStringUTF(env, path);
    if(jpath != NULL) {
        (*env)->CallVoidMethod(env, bridge, mid_share, jpath);
        if((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
        }
        (*env)->DeleteLocalRef(env, jpath);
    }
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
}

bool plat_backup_schedule_set(const char *passphrase, bool on)
{
    JNIEnv *env = NULL;
    bool attached = false;
    jboolean ok = JNI_FALSE;
    if(vm == NULL || bridge == NULL || mid_sched_set == NULL
        || !thread_env(&env, &attached)) {
        return false;
    }
    jstring jpass = (passphrase != NULL)
        ? (*env)->NewStringUTF(env, passphrase) : NULL;
    ok = (*env)->CallBooleanMethod(env, bridge, mid_sched_set, jpass,
        (jboolean)(on ? JNI_TRUE : JNI_FALSE));
    if((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        ok = JNI_FALSE;
    }
    if(jpass != NULL) (*env)->DeleteLocalRef(env, jpass);
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
    return ok == JNI_TRUE;
}

bool plat_backup_schedule_enabled(void)
{
    JNIEnv *env = NULL;
    bool attached = false;
    jboolean on = JNI_FALSE;
    if(vm == NULL || bridge == NULL || mid_sched_on == NULL
        || !thread_env(&env, &attached)) {
        return false;
    }
    on = (*env)->CallBooleanMethod(env, bridge, mid_sched_on);
    if((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        on = JNI_FALSE;
    }
    if(attached) (void)(*vm)->DetachCurrentThread(vm);
    return on == JNI_TRUE;
}

#else /* host */

void plat_wake_lock(uint32_t ms) { (void)ms; }
void plat_wake_release(void) {}
void plat_multicast_lock(bool on) { (void)on; }
bool plat_battery_exempt(void) { return true; }
void plat_open_time_settings(void) { (void)plat_log("time: open time settings is Android-only"); }
void plat_share_file(const char *path) { (void)plat_log("share: Android-only, file %s", path ? path : ""); }
bool plat_backup_schedule_set(const char *passphrase, bool on)
{
    (void)passphrase;
    (void)on;
    (void)plat_log("backup schedule: Android-only");
    return false;
}
bool plat_backup_schedule_enabled(void) { return false; }

#endif
