// The Android window: drawing, touch and the keyboard. The pages are the ones of the PC version.
#include <GLES3/gl3.h>
#include <android/asset_manager_jni.h>
#include <time.h>

#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include "app.h"
#include "diag.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_internal.h"
#include "java.h"
#include "mobile.h"
#include "platform_android.h"
#include "settings.h"
#include "ui_kit.h"
#include "usb_bridge.h"

namespace {

int g_width = 1, g_height = 1;
bool g_backendReady = false;
double g_lastTime = 0;

double Now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}

// ---------- touch ----------

// Drags scroll, taps click. A tap reaches ImGui only when the finger lifts, so a scroll never presses a button.
struct Event {
    int action;  // 0 down, 1 up, 2 move, 3 cancelled
    float x, y;
    double time;
};
std::mutex g_eventMu;
std::vector<Event> g_events;
std::vector<std::string> g_text;  // typed text, "\b" for backspace

struct Touch {
    bool down = false, dragging = false;
    bool stopped = false;  // this touch stopped a moving page, so it is not a tap
    ImVec2 start, last;
    ImGuiID window = 0;
    bool horizontal = false;
    float speed = 0;  // pixels a second
    double lastTime = 0;
    int click = 0;  // frames left of a tap being passed on
    ImVec2 clickPos;
} g_touch;

// The window a drag scrolls: the innermost one under the finger that can move that way, or else the innermost that
// scrolls at all, since the finger may turn around.
ImGuiWindow* ScrollableAt(ImVec2 p, bool horizontal, float d) {
    ImGuiWindow *hovered = nullptr, *unused = nullptr, *any = nullptr;
    ImGui::FindHoveredWindowEx(p, false, &hovered, &unused);
    ImGuiWindow* modal = ImGui::GetTopMostPopupModal();
    if (modal && hovered && hovered->RootWindow != modal->RootWindow) return nullptr;
    for (ImGuiWindow* w = hovered; w; w = w->ParentWindow) {
        float pos = horizontal ? w->Scroll.x : w->Scroll.y, max = horizontal ? w->ScrollMax.x : w->ScrollMax.y;
        if (max > ui::S(2)) {  // less is only rounding
            if (d > 0 ? pos > 0 : pos < max) return w;
            if (!any) any = w;
        }
        if (w == w->RootWindow) break;
    }
    return any;
}

// Returns false at the end of the page.
bool ScrollBy(ImGuiID id, bool horizontal, float d) {
    ImGuiWindow* w = ImGui::FindWindowByID(id);
    if (!w) return false;
    // Several moves can arrive before ImGui applies the first one, so they add up on the target.
    int axis = horizontal ? 0 : 1;
    float from = w->ScrollTarget[axis] < FLT_MAX ? w->ScrollTarget[axis] : w->Scroll[axis];
    float to = ImClamp(from - d, 0.0f, w->ScrollMax[axis]);
    if (horizontal) ImGui::SetScrollX(w, to);
    else ImGui::SetScrollY(w, to);
    return to != from;
}

void HandleTouch(float dt) {
    std::vector<Event> events;
    {
        std::lock_guard<std::mutex> l(g_eventMu);
        events.swap(g_events);
    }
    ImGuiIO& io = ImGui::GetIO();
    Touch& t = g_touch;
    for (auto& e : events) {
        ImVec2 p(e.x, e.y);
        if (e.action == 0) {
            bool wasMoving = fabsf(t.speed) > ui::S(60);
            t = Touch();
            t.down = true;
            t.stopped = wasMoving;
            t.start = t.last = p;
            t.lastTime = e.time;
            if (!wasMoving) io.AddMousePosEvent(p.x, p.y);
        } else if (e.action == 2 && t.down) {
            float dx = p.x - t.start.x, dy = p.y - t.start.y;
            if (!t.dragging && dx * dx + dy * dy > ui::S(9) * ui::S(9)) {
                t.dragging = true;
                // Sideways only for a clearly sideways drag over something that scrolls sideways. A thumb moves in an arc.
                ImGuiWindow* w = fabsf(dx) > fabsf(dy) * 1.5f ? ScrollableAt(t.start, true, dx) : nullptr;
                t.horizontal = w != nullptr;
                if (!w) w = ScrollableAt(t.start, false, dy);
                t.window = w ? w->ID : 0;
                t.last = p;
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            }
            if (t.dragging && t.window) {
                float d = t.horizontal ? p.x - t.last.x : p.y - t.last.y;
                ScrollBy(t.window, t.horizontal, d);
                float step = (float)(e.time - t.lastTime);
                if (step > 0.0005f) t.speed = t.speed * 0.4f + d / step * 0.6f;
            }
            t.last = p;
            t.lastTime = e.time;
        } else if (e.action == 1 && t.down) {
            t.down = false;
            if (!t.dragging && !t.stopped) {
                t.click = 3;
                t.clickPos = p;
            } else if (e.time - t.lastTime > 0.08) {
                t.speed = 0;  // held still before letting go
            }
        } else if (e.action == 3) {
            t = Touch();
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        }
    }
    if (t.click > 0) {
        // One frame each: hover, press, release. ImGui needs to see them apart.
        if (t.click == 3) io.AddMousePosEvent(t.clickPos.x, t.clickPos.y);
        if (t.click == 2) io.AddMouseButtonEvent(0, true);
        if (t.click == 1) io.AddMouseButtonEvent(0, false);
        if (--t.click == 0) t.click = -1;
    } else if (t.click == -1) {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        t.click = 0;
    }
    if (!t.down && t.dragging && fabsf(t.speed) > ui::S(20)) {
        if (ScrollBy(t.window, t.horizontal, t.speed * dt)) t.speed *= expf(-dt * 3.2f);
        else t.speed = 0;
    } else if (!t.down) {
        t.speed = 0;
    }
}

bool TouchActive() { return g_touch.down || g_touch.click != 0 || fabsf(g_touch.speed) > 0; }

std::string Str(JNIEnv* env, jstring s) { return java::ToString(env, s); }

// Next frame in milliseconds.
int DrawFrame() {
    ImGuiIO& io = ImGui::GetIO();
    double now = Now();
    float dt = g_lastTime > 0 ? (float)(now - g_lastTime) : 1.0f / 60;
    g_lastTime = now;
    io.DeltaTime = ImClamp(dt, 0.0001f, 0.1f);
    io.DisplaySize = ImVec2((float)g_width, (float)g_height);
    platform::DeliverPicked();
    HandleTouch(io.DeltaTime);
    {
        std::lock_guard<std::mutex> l(g_eventMu);
        for (auto& s : g_text) {
            if (s == "\b") {
                io.AddKeyEvent(ImGuiKey_Backspace, true);
                io.AddKeyEvent(ImGuiKey_Backspace, false);
            } else {
                io.AddInputCharactersUTF8(s.c_str());
            }
        }
        g_text.clear();
    }
    if (ui::g_styleDirty) {
        ui::g_styleDirty = false;
        ui::ApplyStyle();
        ImGui::GetStyle().ScrollbarSize = ui::S(4);
    }
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    app::Frame();
    ImGui::Render();
    glViewport(0, 0, g_width, g_height);
    glClearColor(0x0a / 255.f, 0x0b / 255.f, 0x0d / 255.f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    static bool keyboard = false;
    if (io.WantTextInput != keyboard) {
        keyboard = io.WantTextInput;
        java::Call("showKeyboard", "(Z)V", (jboolean)keyboard);
    }
    // Every display refresh while something moves, and a little longer so the last change is drawn too.
    static double lastActive = 0;
    if (TouchActive() || app::Animating()) lastActive = now;
    if (now - lastActive < 0.5) return 0;
    return io.WantTextInput ? 33 : 200;
}

}  // namespace

#define JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_johnthefarmer_nezhaflasher_Native_##name

JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    vm->GetEnv((void**)&env, JNI_VERSION_1_6);
    java::Init(vm, env);
    return JNI_VERSION_1_6;
}

JNI(void, init)(JNIEnv* env, jobject, jstring files, jstring libraries, jobject assets, jfloat density) {
    platform::filesDir = Str(env, files);
    platform::libraryDir = Str(env, libraries);
    platform::assets = AAssetManager_fromJava(env, env->NewGlobalRef(assets));
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigInputTrickleEventQueue = true;
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) {
        java::Call("copy", "(Ljava/lang/String;)V", (jstring)java::Str(text));
    };
    Settings saved = LoadSettings();
    ui::g_dpi = density;
    ui::g_userScale = saved.uiScale / 100.0f;
    ui::g_fontScale = saved.fontScale / 100.0f;
    ui::UpdateScale();
    ui::LoadFonts();
    ui::g_styleDirty = true;
    app::Init(nullptr);
}

JNI(void, surfaceCreated)(JNIEnv*, jobject) {
    // Android can throw the GL context away while the app is in the background.
    if (g_backendReady) ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplOpenGL3_Init("#version 300 es");
    g_backendReady = true;
}

JNI(void, surfaceChanged)(JNIEnv*, jobject, jint w, jint h) {
    g_width = w;
    g_height = h;
}

JNI(void, insets)(JNIEnv*, jobject, jint top, jint bottom, jint keyboard) {
    mobile::g_safeTop = (float)top;
    mobile::g_safeBottom = (float)bottom;
    mobile::g_keyboard = (float)keyboard;
}

JNI(jint, frame)(JNIEnv*, jobject) { return DrawFrame(); }

JNI(void, touch)(JNIEnv*, jobject, jint action, jfloat x, jfloat y, jdouble time) {
    std::lock_guard<std::mutex> l(g_eventMu);
    g_events.push_back({action, x, y, time});
}

JNI(void, text)(JNIEnv* env, jobject, jstring s) {
    std::string v = Str(env, s);
    std::lock_guard<std::mutex> l(g_eventMu);
    g_text.push_back(v);
}

JNI(void, resumed)(JNIEnv*, jobject) { app::Resumed(); }
JNI(jboolean, back)(JNIEnv*, jobject) { return app::Back(); }

// Title, step and progress in percent (-1 when unknown), then "1" while the job runs.
JNI(jobjectArray, status)(JNIEnv* env, jobject) {
    std::string title, step;
    float progress = -1;
    bool running = app::Status(title, step, progress);
    std::string values[] = {title, step, std::to_string(progress < 0 ? -1 : (int)(progress * 100)), running ? "1" : "0"};
    jclass cls = env->FindClass("java/lang/String");
    jobjectArray a = env->NewObjectArray(4, cls, nullptr);
    for (int i = 0; i < 4; i++) env->SetObjectArrayElement(a, i, (jstring)java::Str(values[i]));
    return a;
}

JNI(void, picked)(JNIEnv* env, jobject, jstring path) { platform::SetPicked(Str(env, path)); }
JNI(jboolean, downloadProgress)(JNIEnv*, jobject, jlong handle, jlong done, jlong total) { return platform::DownloadProgress(handle, done, total); }
JNI(void, usbNeedsAccess)(JNIEnv*, jobject, jboolean v) { platform::needsUsbAccess = v; }

JNI(void, usbAttached)(JNIEnv* env, jobject, jstring name, jstring serial, jboolean fastboot, jint fd, jint in, jint out, jint packet) {
    usb::Attach(Str(env, name), Str(env, serial), fastboot ? UsbKind::Fastboot : UsbKind::Adb, fd, in, out, packet);
}

JNI(void, usbDetached)(JNIEnv* env, jobject, jstring name) { usb::Detach(Str(env, name)); }
JNI(void, log)(JNIEnv* env, jobject, jstring line) { Diag(Str(env, line)); }
