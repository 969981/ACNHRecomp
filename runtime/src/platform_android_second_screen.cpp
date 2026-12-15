// The second screen (android/java/.../SecondScreen.java; Settings > Controls > Second screen, input.second_screen, off
// by default): a panel of the game's shortcuts on another display, such as a dual-screen handheld's lower screen. Its
// buttons are pad buttons the game already knows (Pockets X, Map +, NookPhone ZL, Reactions ZR) and the drawn
// controls' settings gear: read_pad adds them (platform_android_input.cpp), held as second_screen_buttons.h says.
// Nothing of the game is read or changed. platform_android.cpp shows and hides it on the UI thread.
#include <jni.h>

#include <cstdint>

#include <nx/runtime.h>

#include "platform.h"
#include "platform_android.h"
#include "second_screen_buttons.h"

namespace nx::plat {

namespace {

// SecondScreen.java's buttons, by their index there
constexpr uint64_t kButtons[] = {kX, kPlus, kZL, kZR, kSettingsButton};
constexpr int kButtonCount = int(sizeof(kButtons) / sizeof(kButtons[0]));

HeldButtons g_held;

// UI thread only
jclass g_class = nullptr;  // a global reference
jmethodID g_show = nullptr, g_hide = nullptr;
bool g_failed = false;

// id -1: everything let go (the panel went away)
void JNICALL button(JNIEnv*, jclass, jint id, jboolean down) {
    if (id < 0) return g_held.clear();
    if (id >= kButtonCount) return;
    if (down) g_held.press(kButtons[id], monotonic_ns());
    else g_held.release(kButtons[id]);
}

void JNICALL java_log(JNIEnv* env, jclass, jstring what) {
    const char* s = what ? env->GetStringUTFChars(what, nullptr) : nullptr;
    nx::log("android: second screen: %s", s ? s : "");
    if (s) env->ReleaseStringUTFChars(what, s);
}

// SecondScreen, from the activity's class loader (FindClass on this thread sees the system's classes only), with its
// native methods registered: the library is NativeActivity's, not loaded by that class loader.
bool load(JNIEnv* env, jobject activity) {
    if (g_class) return true;
    if (g_failed) return false;
    if (env->PushLocalFrame(16) != JNI_OK) return env->ExceptionClear(), false;
    auto ok = [&](const void* p) {  // each step stops at a Java exception
        if (env->ExceptionCheck()) return env->ExceptionClear(), false;
        return p != nullptr;
    };
    jclass actc = env->GetObjectClass(activity);
    jmethodID get_loader = ok(actc) ? env->GetMethodID(actc, "getClassLoader", "()Ljava/lang/ClassLoader;") : nullptr;
    jobject loader = ok(get_loader) ? env->CallObjectMethod(activity, get_loader) : nullptr;
    jclass loaderc = ok(loader) ? env->FindClass("java/lang/ClassLoader") : nullptr;
    jmethodID load_class = ok(loaderc) ? env->GetMethodID(loaderc, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : nullptr;
    jstring name = ok(load_class) ? env->NewStringUTF("io.github.acnhrecomp.SecondScreen") : nullptr;
    auto cls = static_cast<jclass>(ok(name) ? env->CallObjectMethod(loader, load_class, name) : nullptr);
    if (ok(cls)) {
        static const JNINativeMethod methods[] = {
            {"nativeButton", "(IZ)V", reinterpret_cast<void*>(button)},
            {"nativeLog", "(Ljava/lang/String;)V", reinterpret_cast<void*>(java_log)},
        };
        const bool registered = env->RegisterNatives(cls, methods, 2) == JNI_OK;
        jmethodID show = ok(registered ? cls : nullptr) ? env->GetStaticMethodID(cls, "show", "(Landroid/app/Activity;)V") : nullptr;
        jmethodID hide = ok(show) ? env->GetStaticMethodID(cls, "hide", "()V") : nullptr;
        if (ok(hide)) {
            g_class = static_cast<jclass>(env->NewGlobalRef(cls));
            g_show = show, g_hide = hide;
        }
    }
    env->PopLocalFrame(nullptr);
    if (!g_class) {
        g_failed = true;
        nx::log("android: second screen: SecondScreen not found; no panel on another display");
    }
    return g_class != nullptr;
}

}  // namespace

void second_screen_ui(JNIEnv* env, jobject activity, bool on) {
    if (!on) g_held.clear();
    if (!on && !g_class) return;  // never shown: nothing to load or put away
    if (!env || !activity || !load(env, activity)) return;
    if (on) env->CallStaticVoidMethod(g_class, g_show, activity);
    else env->CallStaticVoidMethod(g_class, g_hide);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        nx::log("android: second screen: %s failed (a Java exception)", on ? "show" : "hide");
    }
}

uint64_t second_screen_buttons() { return g_held.mask(monotonic_ns()); }

void second_screen_release() { g_held.clear(); }

}  // namespace nx::plat
