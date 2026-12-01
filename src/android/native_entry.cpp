// Single JNI entry point for the Android build.
//
// The resolvers' HTTP layer and the mpv player wrapper both need the JavaVM, so
// this file owns JNI_OnLoad and hands the VM to each component.
#include <jni.h>

namespace res {
void setJavaVm(JavaVM* vm);
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    res::setJavaVm(vm);
    return JNI_VERSION_1_6;
}
