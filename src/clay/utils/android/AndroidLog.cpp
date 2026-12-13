#ifdef CLAY_OS_ANDROID
// class
#include "clay/utils/android/AndroidLog.h"
// standard lib
#include <iostream>

namespace clay::android {

LogStreambuf::LogStreambuf(android_LogPriority priority, const char* tag)
    : mPriority_(priority), mTag_(tag) {
    setp(mBuffer_, mBuffer_ + kBufferSize - 1);
}

int LogStreambuf::overflow(int c) {
    if (c != traits_type::eof()) {
        // setp() left one spare byte past epptr(), so this always fits.
        *pptr() = traits_type::to_char_type(c);
        pbump(1);
    }
    return sync() == 0 ? traits_type::not_eof(c) : traits_type::eof();
}

int LogStreambuf::sync() {
    mLine_.append(pbase(), static_cast<size_t>(pptr() - pbase()));
    setp(mBuffer_, mBuffer_ + kBufferSize - 1);
    // One log entry per finished line; an unfinished one waits for its newline.
    size_t newline;
    while ((newline = mLine_.find('\n')) != std::string::npos) {
        __android_log_write(mPriority_, mTag_, mLine_.substr(0, newline).c_str());
        mLine_.erase(0, newline + 1);
    }
    return 0;
}

StdStreamRedirect::StdStreamRedirect()
    : mCout_(ANDROID_LOG_DEBUG), mCerr_(ANDROID_LOG_ERROR) {
    mOldCout_ = std::cout.rdbuf(&mCout_);
    mOldCerr_ = std::cerr.rdbuf(&mCerr_);
}

StdStreamRedirect::~StdStreamRedirect() {
    std::cout.flush();
    std::cerr.flush();
    std::cout.rdbuf(mOldCout_);
    std::cerr.rdbuf(mOldCerr_);
}

} // namespace clay::android

#endif // CLAY_OS_ANDROID
