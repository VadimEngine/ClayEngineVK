#pragma once
#ifdef CLAY_OS_ANDROID
// standard lib
#include <streambuf>
#include <string>
// third party
#include <android/log.h>

namespace clay::android {

// A std::streambuf that writes each finished line to logcat.
class LogStreambuf : public std::streambuf {
public:
    explicit LogStreambuf(android_LogPriority priority, const char* tag = "AppXR");

private:
    int overflow(int c) override;
    int sync() override;

    static constexpr int kBufferSize = 128;
    android_LogPriority mPriority_;
    const char* mTag_;
    std::string mLine_;
    char mBuffer_[kBufferSize];
};

// While one of these is alive, std::cout and std::cerr go to logcat (cout as debug, cerr as
// error): on Android they otherwise go nowhere. The engine itself logs with LOG_I / LOG_W /
// LOG_E; this catches third-party code and stray prints. Create one at the top of
// android_main.
class StdStreamRedirect {
public:
    StdStreamRedirect();
    ~StdStreamRedirect();

    StdStreamRedirect(const StdStreamRedirect&) = delete;
    StdStreamRedirect& operator=(const StdStreamRedirect&) = delete;

private:
    LogStreambuf mCout_;
    LogStreambuf mCerr_;
    std::streambuf* mOldCout_ = nullptr;
    std::streambuf* mOldCerr_ = nullptr;
};

} // namespace clay::android

#endif // CLAY_OS_ANDROID
