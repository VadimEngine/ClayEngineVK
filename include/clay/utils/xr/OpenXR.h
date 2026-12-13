#pragma once
#ifdef CLAY_PLATFORM_XR

// The one place that includes OpenXR (with its Vulkan and Android bindings). Include this
// instead of <openxr/openxr.h> wherever the platform types (XrGraphicsBindingVulkanKHR,
// XrLoaderInitInfoAndroidKHR, ...) may be needed.
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_PLATFORM_ANDROID
#define VK_USE_PLATFORM_ANDROID_KHR

// third party
#include <jni.h>
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace clay::xr {

// "XR_ERROR_SESSION_LOST" for XR_ERROR_SESSION_LOST, etc. (needs no XrInstance).
const char* resultString(XrResult result);

// Logs a failed OpenXR call (and stops in the debugger in Debug builds). Returns whether
// the call succeeded.
bool checkResult(XrResult result, const char* what, const char* file, int line);

} // namespace clay::xr

// Runs an OpenXR call; if it fails, logs it with `what`. Evaluates to whether it succeeded:
//   if (!OPENXR_OK(xrBeginSession(...), "Failed to begin the session")) return;
#define OPENXR_OK(call, what) ::clay::xr::checkResult((call), (what), __FILE__, __LINE__)
// The same as a statement, for calls whose failure only needs logging. Ends itself, so it
// reads the same with or without a semicolon after it.
#define OPENXR_CHECK(call, what) OPENXR_OK(call, what);

#endif // CLAY_PLATFORM_XR
