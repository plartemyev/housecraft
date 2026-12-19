/* jni.c — what the Java shims call (D40: the logic in C, the shims in
 * Java). The service hands in its bridge object, which is where the
 * locks and the files directory live (platform.c); everything else is a
 * command posted to the net thread.
 */

#include <jni.h>

#include "net.h"
#include "platform.h"

JNIEXPORT void JNICALL
Java_org_housecraft_client_NetBridge_nativeStart(JNIEnv *env, jclass type, jobject bridge,
    jstring passphrase, jboolean wipe)
{
    (void)type;
    JavaVM *vm = NULL;
    if((*env)->GetJavaVM(env, &vm) != JNI_OK || vm == NULL) {
        plat_log("net: no virtual machine from the bridge");
        return;
    }
    plat_attach((void *)vm, (void *)bridge);
    const char *dir = plat_state_dir();
    if(dir == NULL) {
        plat_log("net: the bridge gave no files directory");
        return;
    }
    const char *pass = NULL;
    if(passphrase != NULL) {
        pass = (*env)->GetStringUTFChars(env, passphrase, NULL);
    }
    if(wipe == JNI_TRUE) net_wipe(); /* before the store opens: a phone cleared */
    bool ok = net_start(dir, pass);
    if(pass != NULL) {
        (*env)->ReleaseStringUTFChars(env, passphrase, pass);
    }
    (void)ok;
}

JNIEXPORT void JNICALL
Java_org_housecraft_client_NetBridge_knock(JNIEnv *env, jclass type)
{
    (void)env;
    (void)type;
    net_knock();
}

JNIEXPORT void JNICALL
Java_org_housecraft_client_NetBridge_search(JNIEnv *env, jclass type)
{
    (void)env;
    (void)type;
    net_search_slow();
}

JNIEXPORT void JNICALL
Java_org_housecraft_client_NetBridge_foreground(JNIEnv *env, jclass type, jboolean on)
{
    (void)env;
    (void)type;
    net_foreground(on == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL
Java_org_housecraft_client_NetBridge_running(JNIEnv *env, jclass type)
{
    (void)env;
    (void)type;
    hc_net_status st;
    net_status(&st);
    return st.running ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_housecraft_client_NetBridge_answer(JNIEnv *env, jclass type, jboolean match)
{
    (void)env;
    (void)type;
    net_pair_answer(match == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_housecraft_client_NetBridge_scheduledBackup(JNIEnv *env, jclass type,
    jstring path, jstring passphrase)
{
    (void)type;
    if(path == NULL || passphrase == NULL) return;
    const char *p = (*env)->GetStringUTFChars(env, path, NULL);
    const char *s = (*env)->GetStringUTFChars(env, passphrase, NULL);
    if(p != NULL && s != NULL) {
        net_bundle_export(p, s);
    }
    if(p != NULL) (*env)->ReleaseStringUTFChars(env, path, p);
    if(s != NULL) (*env)->ReleaseStringUTFChars(env, passphrase, s);
}
