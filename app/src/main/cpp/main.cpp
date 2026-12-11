#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#undef STB_IMAGE_WRITE_IMPLEMENTATION

#include "SuiteDispatcher.hpp"
#include "nanovg_gl.h"
#include <EGL/egl.h>
#include <android/configuration.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <array>

struct EngineContext {
    android_app* app = nullptr;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    NVGcontext* vg = nullptr;
    KTUI::Context ui;
    WorickBSuite::SuiteController suite;
    int width = 0;
    int height = 0;
    bool initialized = false;
    bool wakeLockActive = false;
};

static int32_t HandleInputEvent(android_app* app, AInputEvent* event) {
    auto* eng = static_cast<EngineContext*>(app->userData);
    if (!eng || !eng->initialized) return 0;

    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION) {
        int32_t action = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
        int x = static_cast<int>(AMotionEvent_getX(event, 0));
        int y = static_cast<int>(AMotionEvent_getY(event, 0));

        if (action == AMOTION_EVENT_ACTION_DOWN) { eng->ui.OnTouchDown(x, y); return 1; }
        if (action == AMOTION_EVENT_ACTION_MOVE) { eng->ui.OnTouchMove(x, y); return 1; }
        if (action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL) {
            eng->ui.OnTouchUp(x, y);
            return 1;
        }
    }
    return 0;
}

static bool CheckStoragePermJni(ANativeActivity* act) {
    if (!act || !act->vm) return true;
    JNIEnv* env = nullptr; bool att = false;
    if (act->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (act->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return true;
        att = true;
    }
    jclass cls = env->GetObjectClass(act->clazz);
    jmethodID mid = env->GetMethodID(cls, "hasStoragePermission", "()Z");
    jboolean ok = mid ? env->CallBooleanMethod(act->clazz, mid) : JNI_TRUE;
    env->DeleteLocalRef(cls);
    if (att) act->vm->DetachCurrentThread();
    return ok == JNI_TRUE;
}

static void OpenStoragePermJni(ANativeActivity* act) {
    if (!act || !act->vm) return;
    JNIEnv* env = nullptr; bool att = false;
    if (act->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (act->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        att = true;
    }
    jclass cls = env->GetObjectClass(act->clazz);
    jmethodID mid = env->GetMethodID(cls, "openStoragePermission", "()V");
    if (mid) env->CallVoidMethod(act->clazz, mid);
    env->DeleteLocalRef(cls);
    if (att) act->vm->DetachCurrentThread();
}

static void CopyClipboardJni(ANativeActivity* act, const std::string& text) {
    if (!act || !act->vm) return;
    JNIEnv* env = nullptr; bool att = false;
    if (act->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (act->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        att = true;
    }
    jclass cls = env->GetObjectClass(act->clazz);
    jmethodID mid = env->GetMethodID(cls, "copyToClipboard", "(Ljava/lang/String;)V");
    jstring jTxt = env->NewStringUTF(text.c_str());
    if (mid && jTxt) env->CallVoidMethod(act->clazz, mid, jTxt);
    if (jTxt) env->DeleteLocalRef(jTxt);
    env->DeleteLocalRef(cls);
    if (att) act->vm->DetachCurrentThread();
}

static void UpdateSafeAreaFromJni(EngineContext& eng) {
    ANativeActivity* act = eng.app ? eng.app->activity : nullptr;
    if (!act || !act->vm) return;
    JNIEnv* env = nullptr; bool att = false;
    if (act->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (act->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        att = true;
    }
    jclass cls = env->GetObjectClass(act->clazz);
    jmethodID midTop = env->GetMethodID(cls, "getTopInsetPx", "()I");
    jmethodID midBot = env->GetMethodID(cls, "getBottomInsetPx", "()I");
    int topPx = midTop ? env->CallIntMethod(act->clazz, midTop) : 0;
    int botPx = midBot ? env->CallIntMethod(act->clazz, midBot) : 0;
    env->DeleteLocalRef(cls);
    if (att) act->vm->DetachCurrentThread();
    eng.ui.SetSafeAreaInsets(topPx, botPx);
}

static bool InitDisplay(EngineContext& eng) {
    const std::array<EGLint, 15> attribs = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_BLUE_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_RED_SIZE, 8,
        EGL_ALPHA_SIZE, 8, EGL_STENCIL_SIZE, 8, EGL_NONE
    };
    const std::array<EGLint, 3> ctxAttribs = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };

    eng.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(eng.display, nullptr, nullptr);

    EGLConfig config = nullptr;
    EGLint numConfigs = 0;
    eglChooseConfig(eng.display, attribs.data(), &config, 1, &numConfigs);

    eng.surface = eglCreateWindowSurface(eng.display, config, eng.app->window, nullptr);
    eng.context = eglCreateContext(eng.display, config, EGL_NO_CONTEXT, ctxAttribs.data());
    if (eglMakeCurrent(eng.display, eng.surface, eng.surface, eng.context) == EGL_FALSE) return false;

    eglQuerySurface(eng.display, eng.surface, EGL_WIDTH, &eng.width);
    eglQuerySurface(eng.display, eng.surface, EGL_HEIGHT, &eng.height);

    AConfiguration* cfg = AConfiguration_new();
    AConfiguration_fromAssetManager(cfg, eng.app->activity->assetManager);
    float density = static_cast<float>(AConfiguration_getDensity(cfg)) / 160.0f;
    AConfiguration_delete(cfg);

    eng.vg = nvgCreateGLES3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
    eng.ui.ApplyTheme(KTUI::Theme::SilverFang);
    UpdateSafeAreaFromJni(eng);
    eng.ui.InitGLES3(eng.vg, density);
    eng.suite.app.state.needsStoragePermission = !CheckStoragePermJni(eng.app->activity);
    eng.suite.app.state.onRequestStoragePermission = [act = eng.app->activity]() { OpenStoragePermJni(act); };
    eng.suite.app.state.onCopyClipboard = [act = eng.app->activity](const std::string& t) { CopyClipboardJni(act, t); };
    eng.suite.Init(eng.ui);
    eng.initialized = true;
    return true;
}

static void TermDisplay(EngineContext& eng) {
    if (eng.display != EGL_NO_DISPLAY) {
        eglMakeCurrent(eng.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (eng.initialized) {
            eng.ui.Shutdown();
            if (eng.vg) { nvgDeleteGLES3(eng.vg); eng.vg = nullptr; }
            eng.initialized = false;
        }
        if (eng.context != EGL_NO_CONTEXT) eglDestroyContext(eng.display, eng.context);
        if (eng.surface != EGL_NO_SURFACE) eglDestroySurface(eng.display, eng.surface);
        eglTerminate(eng.display);
    }
    eng.display = EGL_NO_DISPLAY;
    eng.context = EGL_NO_CONTEXT;
    eng.surface = EGL_NO_SURFACE;
}

static void HandleAppCmd(android_app* app, int32_t cmd) {
    auto* eng = static_cast<EngineContext*>(app->userData);
    if (!eng) return;
    if (cmd == APP_CMD_INIT_WINDOW && eng->app->window != nullptr) InitDisplay(*eng);
    else if (cmd == APP_CMD_TERM_WINDOW) TermDisplay(*eng);
    else if (cmd == APP_CMD_RESUME && eng->initialized) {
        eng->suite.app.state.needsStoragePermission = !CheckStoragePermJni(app->activity);
    }
    else if (cmd == APP_CMD_WINDOW_RESIZED && eng->initialized) {
        eglQuerySurface(eng->display, eng->surface, EGL_WIDTH, &eng->width);
        eglQuerySurface(eng->display, eng->surface, EGL_HEIGHT, &eng->height);
        UpdateSafeAreaFromJni(*eng);
    }
}

void android_main(android_app* state) {
    EngineContext eng;
    eng.app = state;
    state->userData = &eng;
    state->onAppCmd = HandleAppCmd;
    state->onInputEvent = HandleInputEvent;

    while (true) {
        int events = 0;
        android_poll_source* source = nullptr;
        int timeoutMs = eng.initialized ? 16 : -1;

        while (ALooper_pollOnce(timeoutMs, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
            if (source != nullptr) source->process(state, source);
            if (state->destroyRequested != 0) { TermDisplay(eng); return; }
            timeoutMs = 0;
        }

        bool busy = eng.suite.app.state.isBusy.load();
        if (busy != eng.wakeLockActive) {
            eng.wakeLockActive = busy;
            ANativeActivity_setWindowFlags(state->activity, busy ? AWINDOW_FLAG_KEEP_SCREEN_ON : 0, busy ? 0 : AWINDOW_FLAG_KEEP_SCREEN_ON);
        }

        if (eng.initialized && eng.display != EGL_NO_DISPLAY) {
            eglQuerySurface(eng.display, eng.surface, EGL_WIDTH, &eng.width);
            eglQuerySurface(eng.display, eng.surface, EGL_HEIGHT, &eng.height);
            eng.ui.BeginFrame(eng.width, eng.height);
            eng.suite.app.Render(eng.ui);
            eng.ui.EndFrame();
            eglSwapBuffers(eng.display, eng.surface);
        }
    }
}

