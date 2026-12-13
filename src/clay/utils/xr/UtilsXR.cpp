#ifdef CLAY_PLATFORM_XR
// class
#include "clay/utils/xr/UtilsXR.h"
// standard lib
#include <cmath>
#include <csignal>
#include <string>
// third party
#include <glm/gtc/matrix_transform.hpp>
#include <openxr/openxr_reflection.h>
// clay
#include "clay/utils/common/Logger.h"

namespace clay::xr {

const char* resultString(XrResult result) {
    switch (result) {
#define CLAY_XR_RESULT_CASE(name, value) case name: return #name;
        XR_LIST_ENUM_XrResult(CLAY_XR_RESULT_CASE)
#undef CLAY_XR_RESULT_CASE
        default: return "unknown XrResult";
    }
}

bool checkResult(XrResult result, const char* what, const char* file, int line) {
    if (XR_SUCCEEDED(result)) return true;
    LOG_E("OpenXR: %s (%s, %d) at %s:%d", what, resultString(result), static_cast<int>(result), file, line);
#ifndef NDEBUG
    raise(SIGTRAP); // stop here under a debugger
#endif
    return false;
}

} // namespace clay::xr

namespace {

XrBool32 XRAPI_CALL openXRMessageCallback(XrDebugUtilsMessageSeverityFlagsEXT severity,
                                          XrDebugUtilsMessageTypeFlagsEXT type,
                                          const XrDebugUtilsMessengerCallbackDataEXT* data,
                                          void* /*userData*/) {
    std::string kind;
    if (type & XR_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT) kind += "GEN ";
    if (type & XR_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) kind += "SPEC ";
    if (type & XR_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT) kind += "PERF ";
    if (type & XR_DEBUG_UTILS_MESSAGE_TYPE_CONFORMANCE_BIT_EXT) kind += "CONF ";
    const char* function = data->functionName ? data->functionName : "";
    const char* id = data->messageId ? data->messageId : "";
    const char* message = data->message ? data->message : "";

    if (severity & XR_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        LOG_E("OpenXR [%s] %s: %s - %s", kind.c_str(), function, id, message);
    } else if (severity & XR_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        LOG_W("OpenXR [%s] %s: %s - %s", kind.c_str(), function, id, message);
    } else {
        LOG_I("OpenXR [%s] %s: %s - %s", kind.c_str(), function, id, message);
    }
    return XR_FALSE; // never abort the call that raised it
}

} // namespace

namespace clay::utils {

XrDebugUtilsMessengerEXT createOpenXRDebugUtilsMessenger(XrInstance instance) {
    XrDebugUtilsMessengerCreateInfoEXT createInfo{XR_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    createInfo.messageSeverities = XR_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                   XR_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    createInfo.messageTypes = XR_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                              XR_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                              XR_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT |
                              XR_DEBUG_UTILS_MESSAGE_TYPE_CONFORMANCE_BIT_EXT;
    createInfo.userCallback = openXRMessageCallback;

    // Extension functions are not exported by the loader: look this one up.
    PFN_xrCreateDebugUtilsMessengerEXT create = nullptr;
    const bool found = OPENXR_OK(
        xrGetInstanceProcAddr(instance, "xrCreateDebugUtilsMessengerEXT", reinterpret_cast<PFN_xrVoidFunction*>(&create)),
        "Failed to find xrCreateDebugUtilsMessengerEXT");
    if (!found || create == nullptr) return XR_NULL_HANDLE;

    XrDebugUtilsMessengerEXT messenger = XR_NULL_HANDLE;
    OPENXR_CHECK(create(instance, &createInfo, &messenger), "Failed to create the OpenXR debug messenger")
    return messenger;
}

void destroyOpenXRDebugUtilsMessenger(XrInstance instance, XrDebugUtilsMessengerEXT messenger) {
    PFN_xrDestroyDebugUtilsMessengerEXT destroy = nullptr;
    const bool found = OPENXR_OK(
        xrGetInstanceProcAddr(instance, "xrDestroyDebugUtilsMessengerEXT", reinterpret_cast<PFN_xrVoidFunction*>(&destroy)),
        "Failed to find xrDestroyDebugUtilsMessengerEXT");
    if (!found || destroy == nullptr) return;
    OPENXR_CHECK(destroy(messenger), "Failed to destroy the OpenXR debug messenger")
}

glm::mat4 computeHeadLockViewMatrix(const XrPosef& pose) {
    return glm::mat4_cast(glm::conjugate(glm::quat(pose.orientation.w, pose.orientation.x, pose.orientation.y, pose.orientation.z)));
}

glm::mat4 computeWorldLockViewMatrix(const XrPosef& eyePose, const glm::vec3& cameraPosition, const glm::quat& cameraOrientation, const XrPosef& headPose) {
    const glm::quat eyeOrientation(eyePose.orientation.w, eyePose.orientation.x, eyePose.orientation.y, eyePose.orientation.z);
    const glm::vec3 eyePosition(eyePose.position.x, eyePose.position.y, eyePose.position.z);
    const glm::vec3 headPosition(headPose.position.x, headPose.position.y, headPose.position.z);

    const glm::vec3 rotatedHeadPose = cameraOrientation * headPosition;
    const glm::vec3 rotatedEyePos = cameraOrientation * (eyePosition - headPosition);

    const glm::vec3 eyePositionFinal = rotatedHeadPose + cameraPosition + rotatedEyePos;
    const glm::mat4 translationMatrix = glm::translate(glm::mat4(1.0f), -(eyePositionFinal));

    // Combine rotation and translation for the final view matrix
    return glm::mat4_cast(glm::conjugate(cameraOrientation * eyeOrientation)) * translationMatrix;
}

glm::mat4 computeProjectionMatrix(const XrFovf& fov, float nearZ, float farZ) {
    // The frustum's bounds at the near plane (an eye's field of view is not symmetric).
    const float left = std::tan(fov.angleLeft) * nearZ;
    const float right = std::tan(fov.angleRight) * nearZ;
    const float bottom = std::tan(fov.angleDown) * nearZ;
    const float top = std::tan(fov.angleUp) * nearZ;

    // Vulkan clip space: depth 0..1 (not OpenGL's -1..1, which threw half the depth
    // buffer's range away and clipped at twice the near distance) and Y pointing down,
    // hence the negated Y row.
    glm::mat4 proj = glm::frustumRH_ZO(left, right, bottom, top, nearZ, farZ);
    proj[1][1] = -proj[1][1];
    proj[2][1] = -proj[2][1];
    return proj;
}

bool isRayIntersectingSphere(const glm::vec3& rayOrigin, const glm::vec3& rayDir, const glm::vec3& sphereCenter, float sphereRadius) {
    const glm::vec3 oc = rayOrigin - sphereCenter;

    // Quadratic coefficients
    const float a = glm::dot(rayDir, rayDir);
    const float b = 2.0f * glm::dot(oc, rayDir);
    const float c = glm::dot(oc, oc) - sphereRadius * sphereRadius;

    // Discriminant to check for intersection
    const float discriminant = b * b - 4.0f * a * c;
    return discriminant >= 0;
}

} // namespace clay::utils

#endif // CLAY_PLATFORM_XR
