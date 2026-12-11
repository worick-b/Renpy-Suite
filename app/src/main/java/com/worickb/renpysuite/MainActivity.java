package com.worickb.renpysuite;

import android.Manifest;
import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.net.Uri;
import android.opengl.GLSurfaceView;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.MotionEvent;
import android.view.WindowInsets;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

public class MainActivity extends Activity {

    private static final int TOUCH_DOWN = 0;
    private static final int TOUCH_UP   = 1;
    private static final int TOUCH_MOVE = 2;

    private KtuiGLSurfaceView glView;
    private int topInsetPx = 0;
    private int bottomInsetPx = 0;

    static {
        System.loadLibrary("renpy_suite");
    }

    public native void nativeInit(float density);
    public native void nativeDestroy();
    public native void nativeResize(int w, int h, int topInset, int bottomInset);
    public native int nativeRender();
    public native void nativeTouch(int action, int x, int y);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        glView = new KtuiGLSurfaceView(this);
        setContentView(glView);

        glView.setOnApplyWindowInsetsListener((v, insets) -> {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                Insets sysBars = insets.getInsets(WindowInsets.Type.systemBars());
                topInsetPx = sysBars.top;
                bottomInsetPx = sysBars.bottom;
            } else {
                @SuppressWarnings("deprecation")
                int top = insets.getSystemWindowInsetTop();
                @SuppressWarnings("deprecation")
                int bottom = insets.getSystemWindowInsetBottom();
                topInsetPx = top;
                bottomInsetPx = bottom;
            }

            final int w = v.getWidth();
            final int h = v.getHeight();
            if (w > 0 && h > 0) {
                glView.queueEvent(() -> nativeResize(w, h, topInsetPx, bottomInsetPx));
                glView.requestRender();
            }
            return insets;
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (glView != null) {
            glView.onResume();
            glView.requestRender();
        }
    }

    @Override
    protected void onPause() {
        if (glView != null) {
            glView.cancelPendingRedraw();
            glView.onPause();
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (glView != null) {
            glView.queueEvent(this::nativeDestroy);
        }
        super.onDestroy();
    }

    // --- Métodos chamados pelo C++ via JNI ---

    public void requestRenderFromNative() {
        if (glView != null) glView.requestRender();
    }

    public boolean hasStoragePermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    public void openStoragePermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                intent.setData(Uri.parse("package:" + getPackageName()));
                startActivity(intent);
            } catch (Exception e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else {
            requestPermissions(new String[]{
                Manifest.permission.READ_EXTERNAL_STORAGE,
                Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, 100);
        }
    }

    public void copyToClipboard(final String text) {
        runOnUiThread(() -> {
            ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) {
                cm.setPrimaryClip(ClipData.newPlainText("WorickBSuite Log", text));
            }
        });
    }

    // --- View OpenGL ES 3.0 ---

    private class KtuiGLSurfaceView extends GLSurfaceView implements GLSurfaceView.Renderer {

        private final Runnable redrawRunnable = this::requestRender;

        public KtuiGLSurfaceView(Context context) {
            super(context);
            setEGLContextClientVersion(3);
            setEGLConfigChooser(8, 8, 8, 8, 16, 8);
            setPreserveEGLContextOnPause(true);
            setRenderer(this);
            setRenderMode(RENDERMODE_WHEN_DIRTY);
        }

        public void cancelPendingRedraw() {
            removeCallbacks(redrawRunnable);
        }

        @Override
        public void onSurfaceCreated(GL10 gl, EGLConfig config) {
            nativeInit(getResources().getDisplayMetrics().density);
        }

        @Override
        public void onSurfaceChanged(GL10 gl, int width, int height) {
            nativeResize(width, height, topInsetPx, bottomInsetPx);
        }

        @Override
        public void onDrawFrame(GL10 gl) {
            removeCallbacks(redrawRunnable);
            int nextDelayMs = nativeRender();
            if (nextDelayMs > 0) {
                postDelayed(redrawRunnable, nextDelayMs);
            }
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            final int x = (int) event.getX();
            final int y = (int) event.getY();
            final int action;

            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: action = TOUCH_DOWN; break;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL: action = TOUCH_UP; break;
                case MotionEvent.ACTION_MOVE: action = TOUCH_MOVE; break;
                default: action = -1; break;
            }

            if (action >= 0) {
                queueEvent(() -> nativeTouch(action, x, y));
                requestRender();
            }
            return true;
        }
    }
}

