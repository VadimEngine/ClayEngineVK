#pragma once
#ifdef CLAY_PLATFORM_XR
// third party
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
// clay
#include "clay/utils/common/Utils.h"
#include "clay/utils/xr/OpenXR.h"

namespace clay::utils {

// The OpenXR runtime's own warnings and errors (XR_EXT_debug_utils), sent to the log.
// Returns XR_NULL_HANDLE if the messenger cannot be created.
XrDebugUtilsMessengerEXT createOpenXRDebugUtilsMessenger(XrInstance instance);

void destroyOpenXRDebugUtilsMessenger(XrInstance instance, XrDebugUtilsMessengerEXT messenger);

// View matrix of an eye for content fixed to the head (HUD-like): the eye's pose alone.
glm::mat4 computeHeadLockViewMatrix(const XrPosef& pose);

// View matrix of an eye for the world: the eye's tracked pose carried by the play space,
// which the scene camera places (cameraPos) and turns (cameraOrientation) in the world.
glm::mat4 computeWorldLockViewMatrix(
    const XrPosef& pose, const glm::vec3& cameraPos, const glm::quat& cameraOrientation,
    const XrPosef& headPosition
);

// An eye's (asymmetric) projection for Vulkan: depth 0..1, clip-space Y pointing down.
glm::mat4 computeProjectionMatrix(const XrFovf& fov, float nearZ, float farZ);

bool isRayIntersectingSphere(
    const glm::vec3& rayOrigin, const glm::vec3& rayDir, const glm::vec3& sphereCenter,
    float sphereRadius
);

} // namespace clay::utils

#endif // CLAY_PLATFORM_XR
