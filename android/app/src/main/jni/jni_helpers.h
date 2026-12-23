#pragma once

#include <jni.h>
#include <string>

namespace echolrc::android {

// JNI's NewStringUTF/GetStringUTFChars use modified UTF-8, not filesystem UTF-8.
inline std::string fromJava(JNIEnv *env, jstring value) {
    if (!value) return {};
    jclass type = env->GetObjectClass(value);
    jmethodID getBytes = env->GetMethodID(type, "getBytes", "(Ljava/lang/String;)[B");
    jstring encoding = env->NewStringUTF("UTF-8");
    auto bytes = static_cast<jbyteArray>(env->CallObjectMethod(value, getBytes, encoding));
    std::string result;
    if (bytes) {
        result.resize(static_cast<std::size_t>(env->GetArrayLength(bytes)));
        env->GetByteArrayRegion(bytes, 0, static_cast<jsize>(result.size()), reinterpret_cast<jbyte *>(result.data()));
        env->DeleteLocalRef(bytes);
    }
    env->DeleteLocalRef(encoding);
    env->DeleteLocalRef(type);
    return result;
}

inline jstring toJava(JNIEnv *env, const std::string &value) {
    auto bytes = env->NewByteArray(static_cast<jsize>(value.size()));
    if (!bytes) return nullptr;
    env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(value.size()), reinterpret_cast<const jbyte *>(value.data()));
    jclass type = env->FindClass("java/lang/String");
    jmethodID ctor = env->GetMethodID(type, "<init>", "([BLjava/lang/String;)V");
    jstring encoding = env->NewStringUTF("UTF-8");
    auto result = static_cast<jstring>(env->NewObject(type, ctor, bytes, encoding));
    env->DeleteLocalRef(encoding);
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(bytes);
    return result;
}

class Callback {
public:
    Callback(JNIEnv *env, jobject object, const char *name, const char *signature) : owner_(env) {
        if (!object || env->GetJavaVM(&vm_) != JNI_OK) return;
        jclass type = env->GetObjectClass(object);
        method_ = env->GetMethodID(type, name, signature);
        env->DeleteLocalRef(type);
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (method_) object_ = env->NewGlobalRef(object);
    }
    Callback(const Callback &) = delete;
    Callback &operator=(const Callback &) = delete;
    ~Callback() { if (object_) owner_->DeleteGlobalRef(object_); }

    bool cancelled() const {
        return call([](JNIEnv *env, jobject object, jmethodID method) {
            return env->CallBooleanMethod(object, method) == JNI_TRUE;
        });
    }

    void progress(int percent, const std::string &message) const {
        call([&](JNIEnv *env, jobject object, jmethodID method) {
            auto text = toJava(env, message);
            if (text) {
                env->CallVoidMethod(object, method, static_cast<jint>(percent), text);
                env->DeleteLocalRef(text);
            }
            return false;
        });
    }

private:
    template <typename Fn> bool call(Fn fn) const {
        if (!object_) return false;
        JNIEnv *env = nullptr;
        bool detach = vm_->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_EDETACHED;
        if (detach && vm_->AttachCurrentThread(&env, nullptr) != JNI_OK)
            return false;
        if (!env) return false;
        const bool result = fn(env, object_, method_);
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (detach) vm_->DetachCurrentThread();
        return result;
    }
    JNIEnv *owner_;
    JavaVM *vm_ = nullptr;
    jobject object_ = nullptr;
    jmethodID method_ = nullptr;
};

}  // namespace echolrc::android
