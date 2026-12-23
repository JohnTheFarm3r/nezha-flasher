#include "java.h"

#include <cstdarg>

namespace java {
namespace {
JavaVM* g_vm = nullptr;
jclass g_host = nullptr;

struct Detach {
    bool attached = false;
    ~Detach() {
        if (attached) g_vm->DetachCurrentThread();
    }
};
thread_local Detach t_detach;
}  // namespace

void Init(JavaVM* vm, JNIEnv* env) {
    g_vm = vm;
    jclass c = env->FindClass("com/johnthefarmer/nezhaflasher/Host");
    g_host = (jclass)env->NewGlobalRef(c);
}

JNIEnv* Env() {
    JNIEnv* env = nullptr;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_EDETACHED && g_vm->AttachCurrentThread(&env, nullptr) == JNI_OK) t_detach.attached = true;
    return env;
}

bool Failed(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}

std::string ToString(JNIEnv* env, jstring s) {
    if (!s) return {};
    // Through bytes: JNI's own UTF-8 encodes characters outside the basic plane differently.
    jclass cls = env->GetObjectClass(s);
    jstring charset = env->NewStringUTF("UTF-8");
    auto bytes = (jbyteArray)env->CallObjectMethod(s, env->GetMethodID(cls, "getBytes", "(Ljava/lang/String;)[B"), charset);
    std::string out(env->GetArrayLength(bytes), 0);
    env->GetByteArrayRegion(bytes, 0, (jsize)out.size(), (jbyte*)out.data());
    env->DeleteLocalRef(bytes);
    env->DeleteLocalRef(charset);
    env->DeleteLocalRef(cls);
    return out;
}

Str::Str(const std::string& v) : env(Env()) {
    jbyteArray bytes = env->NewByteArray((jsize)v.size());
    env->SetByteArrayRegion(bytes, 0, (jsize)v.size(), (const jbyte*)v.data());
    jclass cls = env->FindClass("java/lang/String");
    jstring charset = env->NewStringUTF("UTF-8");
    s = (jstring)env->NewObject(cls, env->GetMethodID(cls, "<init>", "([BLjava/lang/String;)V"), bytes, charset);
    env->DeleteLocalRef(charset);
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(bytes);
}

Str::~Str() { env->DeleteLocalRef(s); }

void Call(const char* name, const char* signature, ...) {
    JNIEnv* env = Env();
    va_list args;
    va_start(args, signature);
    env->CallStaticVoidMethodV(g_host, env->GetStaticMethodID(g_host, name, signature), args);
    va_end(args);
    Failed(env);
}

bool CallBool(const char* name, const char* signature, ...) {
    JNIEnv* env = Env();
    va_list args;
    va_start(args, signature);
    bool r = env->CallStaticBooleanMethodV(g_host, env->GetStaticMethodID(g_host, name, signature), args);
    va_end(args);
    return !Failed(env) && r;
}

jobject CallObject(JNIEnv* env, const char* name, const char* signature, ...) {
    va_list args;
    va_start(args, signature);
    jobject r = env->CallStaticObjectMethodV(g_host, env->GetStaticMethodID(g_host, name, signature), args);
    va_end(args);
    return Failed(env) ? nullptr : r;
}

std::string CallString(const char* name, const char* signature, ...) {
    JNIEnv* env = Env();
    va_list args;
    va_start(args, signature);
    auto r = (jstring)env->CallStaticObjectMethodV(g_host, env->GetStaticMethodID(g_host, name, signature), args);
    va_end(args);
    if (Failed(env)) return {};
    std::string s = ToString(env, r);
    env->DeleteLocalRef(r);
    return s;
}

}  // namespace java
