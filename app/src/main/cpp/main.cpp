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
    eng.ui.SetSafeAreaInsets(static_cast<int>(28.0f * density), static_cast<int>(16.0f * density));
    eng.ui.InitGLES3(eng.vg, density);
    eng.suite.Init(eng.ui);
    eng.initialized = true;
    return true;
}
