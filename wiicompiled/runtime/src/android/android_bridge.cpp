// android_bridge.cpp - JNI entry points the Android app (com.wiicompiled.spm) calls into libmain.so.
#if defined(__ANDROID__)

#include "graphics_info.h"
#include "settings_overlay.h"
#include "touch_settings.h"
#include "virtual_remote.h"


#include <SDL3/SDL_system.h>
#include <jni.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace AndroidBridge {

// Ask the activity to start the game again in a fresh process (GameActivity
// .restartForSession), then park this thread until Android ends the process.
bool RestartGame() {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr) {
        return false;
    }
    jclass type = env->GetObjectClass(activity);
    jmethodID restart = type != nullptr ? env->GetMethodID(type, "restartForSession", "()V") : nullptr;
    if (restart == nullptr) {
        env->ExceptionClear();
        return false;
    }
    env->CallVoidMethod(activity, restart);
    env->DeleteLocalRef(activity);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

} // namespace AndroidBridge

extern "C" {

// GameActivity.nativeSetTouchState: the on-screen remote (VirtualRemote::TouchButton bits), how far
// its stick is pushed across, and the phone's motion (shake, tilt -1..1). From the UI thread.
JNIEXPORT void JNICALL Java_com_wiicompiled_spm_GameActivity_nativeSetTouchState(
    JNIEnv*, jclass, jint buttons, jboolean shake, jfloat tilt, jfloat stickX)
{
    VirtualRemote::SetTouchState(static_cast<uint32_t>(buttons), shake == JNI_TRUE, tilt, stickX);
}

// GameActivity.nativeSetTouchMove: the on-screen stick's whole vector for the omni prototype,
// in the game's screen frame (x right, y down). From the UI thread.
JNIEXPORT void JNICALL Java_com_wiicompiled_spm_GameActivity_nativeSetTouchMove(
    JNIEnv*, jclass, jfloat x, jfloat y)
{
    VirtualRemote::SetTouchMove(x, y);
}

// GameActivity.nativeMenuTouch: a finger while a menu is up. phase 0 down, 1 move, 2 up, 3 cancelled.
JNIEXPORT void JNICALL Java_com_wiicompiled_spm_GameActivity_nativeMenuTouch(
    JNIEnv*, jclass, jint id, jint phase, jfloat x, jfloat y)
{
    settings_overlay::TouchInput(id, phase, x, y);
}

// GameActivity.nativeSetInsets: how far a camera cutout reaches in, as fractions of the width.
JNIEXPORT void JNICALL Java_com_wiicompiled_spm_GameActivity_nativeSetInsets(JNIEnv*, jclass, jfloat left, jfloat right)
{
    settings_overlay::SetTouchInsets(left, right);
}

// GameActivity.nativeMenuButton: the on-screen menu button and Back.
JNIEXPORT void JNICALL Java_com_wiicompiled_spm_GameActivity_nativeMenuButton(JNIEnv*, jclass)
{
    settings_overlay::MenuButton();
}

// GameActivity.nativeQuickSwap: the on-screen swap buttons.
JNIEXPORT void JNICALL Java_com_wiicompiled_spm_GameActivity_nativeQuickSwap(JNIEnv*, jclass, jboolean pixl)
{
    settings_overlay::QuickSwap(pixl == JNI_TRUE);
}

// GameActivity.nativeOverlayState: what is up (settings_overlay::OverlayState's bits).
JNIEXPORT jint JNICALL Java_com_wiicompiled_spm_GameActivity_nativeOverlayState(JNIEnv*, jclass)
{
    return static_cast<jint>(settings_overlay::OverlayState());
}

// GameActivity.nativeTouchSettings: every TouchSettings value in order when they changed since
// `revision`, with the new revision last; else null.
JNIEXPORT jintArray JNICALL Java_com_wiicompiled_spm_GameActivity_nativeTouchSettings(JNIEnv* env, jclass, jint revision)
{
    const unsigned now = TouchSettings::Revision();
    if (static_cast<unsigned>(revision) == now) {
        return nullptr;
    }
    jint values[TouchSettings::kCount + 1];
    for (int i = 0; i < TouchSettings::kCount; ++i) {
        values[i] = TouchSettings::Get(static_cast<TouchSettings::Id>(i));
    }
    values[TouchSettings::kCount] = static_cast<jint>(now);
    jintArray out = env->NewIntArray(TouchSettings::kCount + 1);
    if (out != nullptr) {
        env->SetIntArrayRegion(out, 0, TouchSettings::kCount + 1, values);
    }
    return out;
}

// GameActivity.nativeTakeRequest: something a menu row wants the app to do (TouchSettings::Request).
JNIEXPORT jint JNICALL Java_com_wiicompiled_spm_GameActivity_nativeTakeRequest(JNIEnv*, jclass)
{
    return static_cast<jint>(TouchSettings::TakeRequest());
}

// GameActivity.nativeSetTouchPointer: a finger steering Tippi's pointer from the on-screen
// controls (VirtualRemote::SetTouchPointer), as fractions of the screen.
JNIEXPORT void JNICALL Java_com_wiicompiled_spm_GameActivity_nativeSetTouchPointer(
    JNIEnv*, jclass, jfloat x, jfloat y, jboolean down)
{
    VirtualRemote::SetTouchPointer(x, y, down == JNI_TRUE);
}

// GameActivity.nativeGraphicsInfo: the GPU the game is drawing with and whether the GPU
// compatibility fixes are on, as "<name>\n<1|0>"; empty until the renderer has started.
JNIEXPORT jstring JNICALL Java_com_wiicompiled_spm_GameActivity_nativeGraphicsInfo(JNIEnv* env, jclass)
{
    const std::string name = GraphicsInfo::Name();
    if (name.empty()) {
        return env->NewStringUTF("");
    }
    const std::string info = name + "\n" + (GraphicsInfo::CompatActive() ? "1" : "0");
    return env->NewStringUTF(info.c_str());
}

} // extern "C"

#endif // __ANDROID__
