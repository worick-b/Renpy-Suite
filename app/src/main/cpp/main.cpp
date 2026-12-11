#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#undef STB_IMAGE_WRITE_IMPLEMENTATION

#include <jni.h>
#include <GLES3/gl3.h>
#include "nanovg.h"
#define NANOVG_GLES3_IMPLEMENTATION
#include "nanovg_gl.h"
#include "SuiteDispatcher.hpp"

namespace {

enum class TouchAction : jint {
    Down = 0,
    Up   = 1,
    Move = 2
};

struct EngineState {
    NVGcontext* vg = nullptr;
    KTUI::Context ui{};
    WorickBSuite::SuiteController suite{};
    JavaVM* jvm = nullptr;
    jobject activityObj = nullptr;
    jmethodID midRequestRender = nullptr;
    jmethodID midHasPerm = nullptr;
    jmethodID midOpenPerm = nullptr;
    jmethodID midCopyClipboard = nullptr;
    jmethodID midOpenUrl = nullptr;
    jmethodID midCheckUpdate = nullptr;
    int width = 0;
    int height = 0;
};

EngineState g_eng{};

template <typename Fn>
void WithJNIEnv(Fn&& fn) {
    if (!g_eng.jvm || !g_eng.activityObj) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    void* rawEnv = nullptr;

    if (g_eng.jvm->GetEnv(&rawEnv, JNI_VERSION_1_6) != JNI_OK) {
        if (g_eng.jvm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    } else {
        env = static_cast<JNIEnv*>(rawEnv);
    }

    if (env) {
        fn(env);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    if (attached) g_eng.jvm->DetachCurrentThread();
}

void CallVoidStringMethodJNI(jmethodID mid, const std::string& str) {
    if (!mid) return;
    WithJNIEnv([&](JNIEnv* env) {
        jstring jStr = env->NewStringUTF(str.c_str());
        if (jStr) {
            env->CallVoidMethod(g_eng.activityObj, mid, jStr);
            env->DeleteLocalRef(jStr);
        }
    });
}

void OnRequestRedrawJNI() {
    if (g_eng.midRequestRender) {
        WithJNIEnv([](JNIEnv* env) { env->CallVoidMethod(g_eng.activityObj, g_eng.midRequestRender); });
    }
}

bool CheckStoragePermJNI() {
    bool ok = true;
    if (g_eng.midHasPerm) {
        WithJNIEnv([&](JNIEnv* env) {
            ok = (env->CallBooleanMethod(g_eng.activityObj, g_eng.midHasPerm) == JNI_TRUE);
        });
    }
    return ok;
}

void OpenStoragePermJNI() {
    if (g_eng.midOpenPerm) {
        WithJNIEnv([](JNIEnv* env) { env->CallVoidMethod(g_eng.activityObj, g_eng.midOpenPerm); });
    }
}

void SaveSuiteConfig() {
    if (g_eng.suite.app.state.configFilePath.empty()) return;
    g_eng.ui.SetConfigStr("last_dir", g_eng.suite.app.state.currentDir.string());
    g_eng.ui.SaveConfig(g_eng.suite.app.state.configFilePath);
}

void ReleaseNativeResources(JNIEnv* env) {
    if (g_eng.vg) { nvgDeleteGLES3(g_eng.vg); g_eng.vg = nullptr; }
    if (env && g_eng.activityObj) { env->DeleteGlobalRef(g_eng.activityObj); g_eng.activityObj = nullptr; }
    g_eng.midRequestRender = nullptr; g_eng.midHasPerm = nullptr; g_eng.midOpenPerm = nullptr;
    g_eng.midCopyClipboard = nullptr; g_eng.midOpenUrl = nullptr; g_eng.midCheckUpdate = nullptr;
}

} // namespace
