#pragma once
#include <jni.h>

#include <string>

// Calls into the Kotlin object Host from any thread.
namespace java {

void Init(JavaVM* vm, JNIEnv* env);
JNIEnv* Env();  // attaches the calling thread when needed

std::string ToString(JNIEnv* env, jstring s);
bool Failed(JNIEnv* env);  // clears a pending exception

// Static methods of Host.
void Call(const char* name, const char* signature, ...);
bool CallBool(const char* name, const char* signature, ...);
std::string CallString(const char* name, const char* signature, ...);
jobject CallObject(JNIEnv* env, const char* name, const char* signature, ...);

// Java string that is released with the scope.
struct Str {
    JNIEnv* env;
    jstring s;
    explicit Str(const std::string& v);
    ~Str();
    operator jstring() const { return s; }
};

}  // namespace java
