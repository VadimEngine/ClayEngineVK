#ifdef CLAY_OS_ANDROID
// class
#include "clay/application/android/AndroidLifecycle.h"
// standard lib
#include <unistd.h>
// third party
#include <jni.h>

namespace clay::android {

Lifecycle::Lifecycle(android_app* app)
    : mpApp_(app) {
    mpApp_->userData = this;
    mpApp_->onAppCmd = &Lifecycle::handleCommand;

    JNIEnv* env = nullptr;
    mpApp_->activity->vm->AttachCurrentThread(&env, nullptr);
}

Lifecycle::~Lifecycle() {
    mpApp_->onAppCmd = nullptr;
    mpApp_->userData = nullptr;
    mpApp_->activity->vm->DetachCurrentThread();
}

void Lifecycle::handleCommand(android_app* app, int32_t command) {
    auto* self = static_cast<Lifecycle*>(app->userData);
    if (self == nullptr) return;

    // There is no APP_CMD_CREATE: the activity creates the application thread from
    // onCreate(), and that thread calls android_main().
    switch (command) {
        case APP_CMD_RESUME:
            self->mResumed_ = true;
            break;
        case APP_CMD_PAUSE:
            self->mResumed_ = false;
            break;
        case APP_CMD_INIT_WINDOW:
            self->mWindow_ = app->window;
            self->mWindowInitialized_ = true;
            break;
        case APP_CMD_TERM_WINDOW:
        case APP_CMD_DESTROY:
            self->mWindow_ = nullptr;
            break;
        default:
            break;
    }
    if (self->onCommand) self->onCommand(command);
}

void Lifecycle::exitProcess() {
    // _exit: no static destructors or atexit handlers (they would run against a Vulkan
    // device and an activity that are already gone).
    _exit(0);
}

bool Lifecycle::pollEvents(int timeoutMs) {
    // Wait (if asked to) for the first event only, then take whatever else is already there.
    int timeout = timeoutMs;
    while (mpApp_->destroyRequested == 0) {
        android_poll_source* source = nullptr;
        int events = 0;
        if (ALooper_pollOnce(timeout, nullptr, &events, reinterpret_cast<void**>(&source)) < 0) {
            break; // nothing (more) waiting
        }
        if (source != nullptr) {
            source->process(mpApp_, source); // calls handleCommand through onAppCmd
        }
        timeout = 0;
    }
    return mpApp_->destroyRequested == 0;
}

} // namespace clay::android

#endif // CLAY_OS_ANDROID
