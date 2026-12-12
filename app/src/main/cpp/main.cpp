#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#undef STB_IMAGE_WRITE_IMPLEMENTATION

#include <jni.h>
#include <GLES3/gl3.h>
#include "nanovg.h"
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
    jmethodID midKeepScreenOn = nullptr;
    jmethodID midHasPerm = nullptr;
    jmethodID midOpenPerm = nullptr;
    jmethodID midCopyClipboard = nullptr;
    jmethodID midOpenUrl = nullptr;
    jmethodID midCheckUpdate = nullptr;
    int width = 0;
    int height = 0;
    bool lastBusyState = false;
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
    g_eng.midRequestRender = nullptr; g_eng.midKeepScreenOn = nullptr; g_eng.midHasPerm = nullptr;
    g_eng.midOpenPerm = nullptr; g_eng.midCopyClipboard = nullptr; g_eng.midOpenUrl = nullptr;
    g_eng.midCheckUpdate = nullptr; g_eng.lastBusyState = false;
}

} // namespace

extern "C" {

JNIEXPORT void JNICALL
Java_com_worickb_renpysuite_MainActivity_nativeInit(JNIEnv* env, jobject thiz, jfloat density, jstring jCfgPath) {
    if (!env || !thiz) return;
    ReleaseNativeResources(env);

    env->GetJavaVM(&g_eng.jvm);
    g_eng.activityObj = env->NewGlobalRef(thiz);

    if (jCfgPath) {
        if (const char* utf = env->GetStringUTFChars(jCfgPath, nullptr)) {
            g_eng.suite.app.state.configFilePath = utf;
            env->ReleaseStringUTFChars(jCfgPath, utf);
        }
    }

    if (jclass cls = env->GetObjectClass(thiz)) {
        g_eng.midRequestRender = env->GetMethodID(cls, "requestRenderFromNative", "()V");
        g_eng.midKeepScreenOn  = env->GetMethodID(cls, "setKeepScreenOn", "(Z)V");
        g_eng.midHasPerm       = env->GetMethodID(cls, "hasStoragePermission", "()Z");
        g_eng.midOpenPerm      = env->GetMethodID(cls, "openStoragePermission", "()V");
        g_eng.midCopyClipboard = env->GetMethodID(cls, "copyToClipboard", "(Ljava/lang/String;)V");
        g_eng.midOpenUrl       = env->GetMethodID(cls, "openUrl", "(Ljava/lang/String;)V");
        g_eng.midCheckUpdate   = env->GetMethodID(cls, "checkGitHubUpdate", "(Ljava/lang/String;)V");
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    g_eng.vg = nvgCreateGLES3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
    g_eng.ui.ApplyTheme(KTUI::Theme::SilverFang);
    if (!g_eng.suite.app.state.configFilePath.empty()) {
        g_eng.ui.LoadConfig(g_eng.suite.app.state.configFilePath);
        std::string savedDir = g_eng.ui.GetConfigStr("last_dir");
        if (!savedDir.empty()) g_eng.suite.app.state.currentDir = savedDir;
    }
    g_eng.ui.InitGLES3(g_eng.vg, density);
    g_eng.ui.onRequestRedraw = OnRequestRedrawJNI;

    auto& st = g_eng.suite.app.state;
    st.needsStoragePermission = !CheckStoragePermJNI();
    st.onRequestStoragePermission = OpenStoragePermJNI;
    st.onCopyClipboard = [](const std::string& t) { CallVoidStringMethodJNI(g_eng.midCopyClipboard, t); };
    st.onOpenUrl = [](const std::string& u) { CallVoidStringMethodJNI(g_eng.midOpenUrl, u); };
    st.onCheckUpdate = [](const std::string& v) { CallVoidStringMethodJNI(g_eng.midCheckUpdate, v); };
    st.onSaveConfig = SaveSuiteConfig;
    g_eng.suite.Init(g_eng.ui);
}

JNIEXPORT void JNICALL
Java_com_worickb_renpysuite_MainActivity_nativeUpdateResult(JNIEnv* env, jobject, jstring jTag, jstring jUrl, jboolean jNewer, jboolean jErr) {
    auto& st = g_eng.suite.app.state;
    st.checkingUpdate = false;
    std::string tag, url;
    if (jTag) {
        if (const char* u = env->GetStringUTFChars(jTag, nullptr)) { tag = u; env->ReleaseStringUTFChars(jTag, u); }
    }
    if (jUrl) {
        if (const char* u = env->GetStringUTFChars(jUrl, nullptr)) { url = u; env->ReleaseStringUTFChars(jUrl, u); }
    }
    if (jErr == JNI_TRUE) {
        st.updateAvailable = false;
        st.updateStatusText = "Sem conexão / Erro";
        g_eng.ui.Toast("Falha ao verificar atualização.", g_eng.ui.style.danger, 2500);
    } else if (jNewer == JNI_TRUE) {
        st.updateAvailable = true;
        if (!url.empty()) st.latestReleaseUrl = url;
        st.updateStatusText = "Nova versão: " + tag;
        g_eng.ui.Toast("Nova versão disponível: " + tag, g_eng.ui.style.success, 3000);
    } else {
        st.updateAvailable = false;
        st.updateStatusText = "Atualizado (v" + st.appVersion + ")";
        g_eng.ui.Toast("Você já está na versão mais recente!", g_eng.ui.style.success, 2500);
    }
}

JNIEXPORT void JNICALL
Java_com_worickb_renpysuite_MainActivity_nativeDestroy(JNIEnv* env, jobject) {
    SaveSuiteConfig();
    ReleaseNativeResources(env);
}

JNIEXPORT void JNICALL
Java_com_worickb_renpysuite_MainActivity_nativeResize(JNIEnv*, jobject, jint w, jint h, jint topInset, jint bottomInset) {
    g_eng.width = w; g_eng.height = h;
    g_eng.ui.SetSafeAreaInsets(topInset, bottomInset);
}

JNIEXPORT jint JNICALL
Java_com_worickb_renpysuite_MainActivity_nativeRender(JNIEnv*, jobject) {
    if (g_eng.width <= 0 || g_eng.height <= 0 || !g_eng.vg) return 0;

    bool busy = g_eng.suite.app.state.isBusy.load();
    if (busy != g_eng.lastBusyState) {
        g_eng.lastBusyState = busy;
        if (g_eng.midKeepScreenOn) {
            WithJNIEnv([&](JNIEnv* env) {
                env->CallVoidMethod(g_eng.activityObj, g_eng.midKeepScreenOn, static_cast<jboolean>(busy));
            });
        }
    }

    if (g_eng.suite.app.state.needsStoragePermission && CheckStoragePermJNI()) {
        g_eng.suite.app.state.needsStoragePermission = false;
    }

    g_eng.ui.BeginFrame(g_eng.width, g_eng.height);
    if (g_eng.ui.safeAreaTop > 0) {
        int topDp = static_cast<int>(static_cast<float>(g_eng.ui.safeAreaTop) / std::max(0.01f, g_eng.ui.dpiScale));
        if (topDp > 0) g_eng.ui.Spacing(topDp);
    }
    g_eng.suite.app.Render(g_eng.ui);
    g_eng.ui.EndFrame();

    return busy ? 16 : static_cast<jint>(g_eng.ui.GetNextFrameDelayMs());
}

JNIEXPORT void JNICALL
Java_com_worickb_renpysuite_MainActivity_nativeTouch(JNIEnv*, jobject, jint action, jint x, jint y) {
    switch (static_cast<TouchAction>(action)) {
        case TouchAction::Down: g_eng.ui.OnTouchDown(x, y); break;
        case TouchAction::Up:   g_eng.ui.OnTouchUp(x, y);   break;
        case TouchAction::Move: g_eng.ui.OnTouchMove(x, y); break;
        default: break;
    }
}

} // extern "C"
