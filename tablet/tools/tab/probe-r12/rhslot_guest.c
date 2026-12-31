#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

static jint jset_identity(JNIEnv *env, jclass cls, jint uid, jint gid, jintArray jgids) {
    (void)cls;
    jsize ng = jgids ? (*env)->GetArrayLength(env, jgids) : 0;
    gid_t *sup = NULL;
    if (ng > 0) {
        jint *elems = (*env)->GetIntArrayElements(env, jgids, NULL);
        sup = (gid_t *)calloc((size_t)ng, sizeof(gid_t));
        if (!sup || !elems) {
            if (elems) (*env)->ReleaseIntArrayElements(env, jgids, elems, JNI_ABORT);
            free(sup);
            return -ENOMEM;
        }
        for (jsize i = 0; i < ng; i++) sup[i] = (gid_t)elems[i];
        (*env)->ReleaseIntArrayElements(env, jgids, elems, JNI_ABORT);
        if (setgroups((size_t)ng, sup) != 0) {
            int e = -errno;
            free(sup);
            return e;
        }
        free(sup);
    } else {
        gid_t dummy = 0;
        if (setgroups(0, &dummy) != 0) return -errno;
    }
    if (setresgid((gid_t)gid, (gid_t)gid, (gid_t)gid) != 0) return -errno;
    if (setresuid((uid_t)uid, (uid_t)uid, (uid_t)uid) != 0) return -errno;
    if ((uid % 100000) >= 10000) {
        struct { uint32_t version; int pid; } hdr = { 0x20080522u, 0 };
        struct { uint32_t effective; uint32_t permitted; uint32_t inheritable; } data[2] = {{0}};
        if (syscall(__NR_capset, &hdr, data) != 0) return -errno;   /* an app never starts with more than it should have */
    }
    return 0;
}

static void jset_prctl_name(JNIEnv *env, jclass cls, jstring jname) {
    (void)cls;
    if (!jname) return;
    const char *s = (*env)->GetStringUTFChars(env, jname, NULL);
    if (s) {
        (void)prctl(PR_SET_NAME, s, 0, 0, 0);
        (*env)->ReleaseStringUTFChars(env, jname, s);
    }
}

static jfieldID g_fd;

/* Allowlist for the spawn socket: the spawn broker (zygote_broker) registers itself in the binder broker as
 * uid 0 u:r:zygote:s0, so rhshim's getsockopt (RHB_PIDCON) reports uid 0 for it; every guest app keeps its own
 * uid. Raw host uid cannot tell guest processes apart (all share the app's uid), so ask the broker. */
static jboolean jpeer_is_us(JNIEnv *env, jclass cls, jobject jfd) {
    (void)cls;
    int fd = (*env)->GetIntField(env, jfd, g_fd);
    struct ucred cr;
    socklen_t len = sizeof cr;
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &len) == 0 && cr.uid == 0;
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    JNIEnv *env = NULL;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass cls = (*env)->FindClass(env, "dev/iml1s/rehost/SlotLauncher");
    if (!cls) return JNI_ERR;
    jclass fdc = (*env)->FindClass(env, "java/io/FileDescriptor");
    if (!fdc || !(g_fd = (*env)->GetFieldID(env, fdc, "descriptor", "I"))) return JNI_ERR;
    static const JNINativeMethod methods[] = {
        {"nativeSetIdentity", "(II[I)I", (void *)jset_identity},
        {"nativeSetPrctlName", "(Ljava/lang/String;)V", (void *)jset_prctl_name},
        {"nativePeerIsUs", "(Ljava/io/FileDescriptor;)Z", (void *)jpeer_is_us},
    };
    if ((*env)->RegisterNatives(env, cls, methods, 3) < 0) return JNI_ERR;
    return JNI_VERSION_1_6;
}
