#pragma once
#ifdef CLAY_OS_ANDROID
// standard lib
#include <cstdint>
#include <functional>
// third party
#include <android/asset_manager.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>

namespace clay::android {

// The Android side of a native-activity app: the activity's lifecycle (resumed? has a
// window? asked to quit?) and its event queue. Nothing here knows about Vulkan or OpenXR,
// so any app running on Android can use it; clay::XRSystem does.
//
// It takes over android_app::userData and android_app::onAppCmd. An app that wants to see
// the commands itself sets onCommand.
class Lifecycle {
public:
    // Also attaches the calling thread (the android_main thread) to the Java VM, which the
    // OpenXR loader and JNI calls need; the destructor detaches it.
    explicit Lifecycle(android_app* app);
    ~Lifecycle();

    Lifecycle(const Lifecycle&) = delete;
    Lifecycle& operator=(const Lifecycle&) = delete;

    // Handles the OS events that are waiting. timeoutMs is how long to wait for the first
    // one: 0 = don't wait (a frame is due), -1 = sleep until something happens (nothing to
    // draw). Returns false once the OS has asked the app to quit.
    bool pollEvents(int timeoutMs);

    // Between onResume and onPause: the activity is in the foreground.
    bool isResumed() const { return mResumed_; }
    // The window the activity currently has (null between TERM_WINDOW and INIT_WINDOW).
    ANativeWindow* getWindow() const { return mWindow_; }
    // True from the first INIT_WINDOW on.
    bool hasHadWindow() const { return mWindowInitialized_; }
    bool isDestroyRequested() const { return mpApp_->destroyRequested != 0; }

    android_app* getApp() const { return mpApp_; }
    AAssetManager* getAssetManager() const { return mpApp_->activity->assetManager; }

    // Ends the process, at the very end of android_main. Android keeps a native activity's
    // process alive after the activity is destroyed and starts the next launch inside it:
    // android_main then runs a second time over the first run's statics and whatever it
    // left undestroyed (e.g. OpenXR allows one instance per process, so the second start
    // failed). Ending the process makes every launch a fresh one.
    [[noreturn]] static void exitProcess();

    // Called for every APP_CMD_* after the state above has been updated.
    std::function<void(int32_t command)> onCommand;

private:
    static void handleCommand(android_app* app, int32_t command);

    android_app* mpApp_;
    ANativeWindow* mWindow_ = nullptr;
    bool mWindowInitialized_ = false;
    bool mResumed_ = false;
};

} // namespace clay::android

#endif // CLAY_OS_ANDROID
