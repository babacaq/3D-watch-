// Фоновый рендер (процесс ":render"): свой поток, свой EGL-контекст и pbuffer, без окна.
// Java (RenderForegroundService) вызывает nativeRender из своего потока; кадры уходят обратно в Java, в VideoExporter.
#include <EGL/egl.h>
#include <jni.h>

#include <exception>
#include <memory>
#include <string>
#include <vector>

#include "app.h"
#include "log.h"

using namespace eng;

namespace {

std::string fromJava(JNIEnv* env, jstring js) {
    if (!js) return "";
    const char* cs = env->GetStringUTFChars(js, nullptr);
    std::string s = cs ? cs : "";
    if (cs) env->ReleaseStringUTFChars(js, cs);
    return s;
}

bool threw(JNIEnv* env) {
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); return true; }
    return false;
}

struct Offscreen {
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLSurface surf = EGL_NO_SURFACE;
    EGLContext ctx = EGL_NO_CONTEXT;

    bool open(int w, int h) {
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, nullptr, nullptr)) return false;
        const EGLint ca[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8,
                             EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE};
        EGLConfig cfg = nullptr;
        EGLint n = 0;
        if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) return false;
        const EGLint cx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, cx);
        if (ctx == EGL_NO_CONTEXT) return false;
        const EGLint pb[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
        surf = eglCreatePbufferSurface(dpy, cfg, pb);
        if (surf == EGL_NO_SURFACE) return false;
        return eglMakeCurrent(dpy, surf, surf, ctx) == EGL_TRUE;
    }

    ~Offscreen() {
        if (dpy == EGL_NO_DISPLAY) return;
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surf != EGL_NO_SURFACE) eglDestroySurface(dpy, surf);
        if (ctx != EGL_NO_CONTEXT) eglDestroyContext(dpy, ctx);
        eglTerminate(dpy);
    }
};

std::string run(JNIEnv* env, jobject service, const std::string& dataDir, const std::string& jobPath) {
    jclass cls = env->GetObjectClass(service);
    const jmethodID midBegin = env->GetMethodID(cls, "videoBegin", "(IIIILjava/lang/String;)Z");
    const jmethodID midFrame = env->GetMethodID(cls, "videoFrame", "(Ljava/nio/ByteBuffer;III)Z");
    const jmethodID midEnd = env->GetMethodID(cls, "videoEnd", "()Z");
    const jmethodID midAudio = env->GetMethodID(cls, "videoAudio", "(Ljava/lang/String;)V");
    const jmethodID midCancel = env->GetMethodID(cls, "videoCancel", "()V");
    const jmethodID midCancelled = env->GetMethodID(cls, "isCancelled", "()Z");
    const jmethodID midProgress = env->GetMethodID(cls, "onProgress", "(II)V");
    const jmethodID midStage = env->GetMethodID(cls, "onStage", "(Ljava/lang/String;)V");
    env->DeleteLocalRef(cls);
    if (threw(env)) return "fail\tВнутренняя ошибка фонового рендера";
    // этапы пишутся в журнал: по нему видно, где рендер остановился (только ASCII и кириллица из BMP)
    const auto stage = [=](const std::string& line) {
        jstring js = env->NewStringUTF(line.c_str());
        env->CallVoidMethod(service, midStage, js);
        env->DeleteLocalRef(js);
        threw(env);
    };

    const int kW = 540, kH = 960;   // размер pbuffer не влияет на видео: кадры рисуются в свои буферы нужного разрешения
    Offscreen gl;                   // объявлен раньше приложения: удаляется после него
    if (!gl.open(kW, kH)) return "fail\tНе удалось создать OpenGL-контекст для фона";

    const auto glText = [](GLenum what) { const GLubyte* s = glGetString(what); return std::string(s ? (const char*)s : "?"); };
    stage("EGL готов: " + glText(GL_RENDERER) + ", " + glText(GL_VERSION));
    auto app = std::make_unique<App>();
    app->plat.dataDir = dataDir;
    app->plat.videoBegin = [=](int w, int h, int fps, int mbps, const std::string& name) {
        jstring jn = env->NewStringUTF(name.c_str());
        jboolean ok = env->CallBooleanMethod(service, midBegin, w, h, fps, mbps, jn);
        env->DeleteLocalRef(jn);
        return !threw(env) && ok;
    };
    app->plat.videoFrame = [=](const uint8_t* rgba, int w, int h, int index) {
        jobject bb = env->NewDirectByteBuffer((void*)rgba, (jlong)w * h * 4);
        if (!bb) { threw(env); return false; }
        jboolean ok = env->CallBooleanMethod(service, midFrame, bb, w, h, index);
        env->DeleteLocalRef(bb);
        return !threw(env) && ok;
    };
    app->plat.videoEnd = [=]() {
        jboolean ok = env->CallBooleanMethod(service, midEnd);
        return !threw(env) && ok;
    };
    app->plat.videoAudio = [=](const std::string& path) {
        jstring jp = env->NewStringUTF(path.c_str());
        env->CallVoidMethod(service, midAudio, jp);
        env->DeleteLocalRef(jp);
        threw(env);
    };
    app->plat.videoCancel = [=]() {
        env->CallVoidMethod(service, midCancel);
        threw(env);
    };

    if (!app->initGL(kW, kH, 2.f)) return "fail\tНе удалось запустить OpenGL ES 3.0 в фоне";
    stage("графика движка готова, открывается проект");
    std::string out, err;
    if (!app->headlessOpen(jobPath, &err)) {
        out = "fail\t" + err;
    } else {
        stage("проект открыт, объектов " + std::to_string(app->scene.objects.size()));
        int logged = 0;
        for (;;) {
            const bool stop = env->CallBooleanMethod(service, midCancelled);
            if (threw(env) || stop) { app->headlessCancel(); break; }
            if (!app->headlessStep()) break;
            int done = 0, total = 0;
            app->headlessProgress(done, total);
            // первые кадры по одному, дальше каждый десятый
            if (done != logged && (done <= 3 || done % 10 == 0)) { logged = done; stage("кадр " + std::to_string(done) + " из " + std::to_string(total)); }
            env->CallVoidMethod(service, midProgress, (jint)done, (jint)total);
            threw(env);
        }
        out = std::string(app->lastExportOk() ? "ok\t" : "fail\t") + app->lastExportInfo;
    }
    app->shutdown();
    return out;
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_dev_mobile3d_engine_RenderForegroundService_nativeRender(JNIEnv* env, jobject service, jstring jDataDir, jstring jJobPath) {
    std::string result;
    try {
        result = run(env, service, fromJava(env, jDataDir), fromJava(env, jJobPath));
    } catch (const std::exception& e) {
        ENG_LOG("background render: %s", e.what());
        result = "fail\tФоновому рендеру не хватило памяти";
    }
    return env->NewStringUTF(result.c_str());
}
