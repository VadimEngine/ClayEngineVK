#ifdef CLAY_PLATFORM_XR
// class
#include "clay/application/xr/XRSystem.h"
// standard lib
#include <algorithm>
#include <cstring>
#include <stdexcept>
// clay
#include "clay/graphics/xr/GraphicsContextXR.h"
#include "clay/utils/common/Logger.h"
#include "clay/utils/xr/UtilsXR.h"

namespace clay {

namespace {

const XrPosef kIdentityPose = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};

const char* sessionStateName(XrSessionState state) {
    switch (state) {
        case XR_SESSION_STATE_IDLE: return "IDLE";
        case XR_SESSION_STATE_READY: return "READY";
        case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
        case XR_SESSION_STATE_VISIBLE: return "VISIBLE (shown, no input focus)";
        case XR_SESSION_STATE_FOCUSED: return "FOCUSED";
        case XR_SESSION_STATE_STOPPING: return "STOPPING";
        case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
        case XR_SESSION_STATE_EXITING: return "EXITING";
        default: return "UNKNOWN";
    }
}

void copyName(char* destination, size_t capacity, const std::string& name) {
    std::strncpy(destination, name.c_str(), capacity - 1);
    destination[capacity - 1] = '\0';
}

} // namespace

XRSystem::XRSystem(android_app* pAndroidApp)
    : mLifecycle_(pAndroidApp) {}

void XRSystem::initialize() {
    initializeLoader();
    createInstance();
    createDebugMessenger();
    logRuntime();
    querySystem();
    chooseViewConfiguration();
    chooseEnvironmentBlendMode();
    createSession();
    createReferenceSpaces();
    createSwapchains();
    mpGraphicsContext_->CreateRenderPass(
        {mColorSwapchain_.swapchainFormat},
        mDepthSwapchain_.swapchainFormat,
        getViewCount()
    );

    // The activity gets its window shortly after it starts: wait for it.
    while (!mLifecycle_.hasHadWindow() && mApplicationRunning_) {
        pollEvents();
    }
}

void XRSystem::finalize() {
    if (mpGraphicsContext_ != nullptr && mSession_ != XR_NULL_HANDLE) {
        // Nothing the session's images are used by may still be running on the GPU.
        mpGraphicsContext_->getDevice().waitIdle();
    }
    destroySwapchain(mColorSwapchain_);
    destroySwapchain(mDepthSwapchain_);
    if (mLocalSpace_ != XR_NULL_HANDLE) {
        OPENXR_CHECK(xrDestroySpace(mLocalSpace_), "Failed to destroy the local space")
        mLocalSpace_ = XR_NULL_HANDLE;
    }
    if (mHeadSpace_ != XR_NULL_HANDLE) {
        OPENXR_CHECK(xrDestroySpace(mHeadSpace_), "Failed to destroy the head space")
        mHeadSpace_ = XR_NULL_HANDLE;
    }
    if (mSession_ != XR_NULL_HANDLE) {
        OPENXR_CHECK(xrDestroySession(mSession_), "Failed to destroy the session")
        mSession_ = XR_NULL_HANDLE;
        mSessionRunning_ = false;
    }
    if (mDebugMessenger_ != XR_NULL_HANDLE) {
        utils::destroyOpenXRDebugUtilsMessenger(mInstance_, mDebugMessenger_);
        mDebugMessenger_ = XR_NULL_HANDLE;
    }
    if (mInstance_ != XR_NULL_HANDLE) {
        OPENXR_CHECK(xrDestroyInstance(mInstance_), "Failed to destroy the instance")
        mInstance_ = XR_NULL_HANDLE;
    }
}

void XRSystem::pollEvents() {
    // How long to wait for the OS: resumed -> not at all, a frame is due. Paused with the
    // session still running -> the app doesn't render (see shouldRender), so wake a few
    // times a second to pump the OpenXR events that end or resume the session. Paused with
    // the session stopped -> sleep until the OS has something to say.
    int timeoutMs = 0;
    if (!mLifecycle_.isResumed()) {
        timeoutMs = mSessionRunning_ ? 100 : -1;
    }
    if (!mLifecycle_.pollEvents(timeoutMs)) {
        mApplicationRunning_ = false;
        return;
    }
    if (mInstance_ != XR_NULL_HANDLE) {
        pollXrEvents();
    }
}

bool XRSystem::isSessionActive() const {
    return mSessionState_ == XR_SESSION_STATE_SYNCHRONIZED ||
           mSessionState_ == XR_SESSION_STATE_VISIBLE ||
           mSessionState_ == XR_SESSION_STATE_FOCUSED;
}

void XRSystem::initializeLoader() {
    // On Android the loader must be told about the Java VM and the activity before
    // anything else in OpenXR is called.
    PFN_xrInitializeLoaderKHR initializeLoader = nullptr;
    const bool found = OPENXR_OK(
        xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", reinterpret_cast<PFN_xrVoidFunction*>(&initializeLoader)),
        "Failed to find xrInitializeLoaderKHR");
    if (!found || initializeLoader == nullptr) {
        throw std::runtime_error("OpenXR loader: xrInitializeLoaderKHR is not available");
    }
    const android_app* app = mLifecycle_.getApp();
    XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    loaderInfo.applicationVM = app->activity->vm;
    loaderInfo.applicationContext = app->activity->clazz;
    const bool initialized = OPENXR_OK(
        initializeLoader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loaderInfo)),
        "Failed to initialize the OpenXR loader");
    if (!initialized) {
        throw std::runtime_error("OpenXR loader: initialization failed");
    }
}

void XRSystem::createInstance() {
    XrApplicationInfo applicationInfo{};
    copyName(applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, mApplicationName_);
    applicationInfo.applicationVersion = 1;
    copyName(applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "ClayEngineVK");
    applicationInfo.engineVersion = 1;
    applicationInfo.apiVersion = XR_CURRENT_API_VERSION;

    // What the runtime offers.
    uint32_t extensionCount = 0;
    OPENXR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &extensionCount, nullptr),
                 "Failed to count the instance extensions")
    std::vector<XrExtensionProperties> available(extensionCount, {XR_TYPE_EXTENSION_PROPERTIES});
    OPENXR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, extensionCount, &extensionCount, available.data()),
                 "Failed to enumerate the instance extensions")
    const auto isAvailable = [&](const char* name) {
        return std::any_of(available.begin(), available.end(), [&](const XrExtensionProperties& e) {
            return std::strcmp(e.extensionName, name) == 0;
        });
    };

    // Required: rendering with Vulkan. Optional: the Android instance info some runtimes
    // want, and (Debug builds) the runtime's debug messages.
    mActiveInstanceExtensions_.clear();
    if (!isAvailable(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME)) {
        throw std::runtime_error("The OpenXR runtime does not support " XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
    }
    mActiveInstanceExtensions_.emplace_back(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
    const bool androidCreateInfo = isAvailable(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
    if (androidCreateInfo) {
        mActiveInstanceExtensions_.emplace_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
    }
#ifndef NDEBUG
    if (isAvailable(XR_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        mActiveInstanceExtensions_.emplace_back(XR_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }
#endif
    std::vector<const char*> extensionNames;
    for (const std::string& name : mActiveInstanceExtensions_) extensionNames.push_back(name.c_str());

    XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidInfo.applicationVM = mLifecycle_.getApp()->activity->vm;
    androidInfo.applicationActivity = mLifecycle_.getApp()->activity->clazz;

    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    createInfo.next = androidCreateInfo ? &androidInfo : nullptr;
    createInfo.applicationInfo = applicationInfo;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(extensionNames.size());
    createInfo.enabledExtensionNames = extensionNames.data();
    const bool created = OPENXR_OK(xrCreateInstance(&createInfo, &mInstance_), "Failed to create the instance");
    if (!created) {
        throw std::runtime_error("OpenXR: could not create the instance (is an OpenXR runtime active?)");
    }
}

void XRSystem::createDebugMessenger() {
    const bool enabled = std::find(mActiveInstanceExtensions_.begin(), mActiveInstanceExtensions_.end(),
                                   XR_EXT_DEBUG_UTILS_EXTENSION_NAME) != mActiveInstanceExtensions_.end();
    if (enabled) {
        mDebugMessenger_ = utils::createOpenXRDebugUtilsMessenger(mInstance_);
    }
}

void XRSystem::logRuntime() {
    XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
    if (OPENXR_OK(xrGetInstanceProperties(mInstance_, &properties), "Failed to get the instance properties")) {
        LOG_I("OpenXR runtime: %s %d.%d.%d", properties.runtimeName,
              static_cast<int>(XR_VERSION_MAJOR(properties.runtimeVersion)),
              static_cast<int>(XR_VERSION_MINOR(properties.runtimeVersion)),
              static_cast<int>(XR_VERSION_PATCH(properties.runtimeVersion)));
    }
}

void XRSystem::querySystem() {
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    const bool found = OPENXR_OK(xrGetSystem(mInstance_, &systemInfo, &mSystemId_), "Failed to get the system");
    if (!found) {
        throw std::runtime_error("OpenXR: no head-mounted display system");
    }
    XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
    if (OPENXR_OK(xrGetSystemProperties(mInstance_, mSystemId_, &properties), "Failed to get the system properties")) {
        LOG_I("OpenXR system: %s", properties.systemName);
    }
}

void XRSystem::chooseViewConfiguration() {
    uint32_t count = 0;
    OPENXR_CHECK(xrEnumerateViewConfigurations(mInstance_, mSystemId_, 0, &count, nullptr),
                 "Failed to count the view configurations")
    std::vector<XrViewConfigurationType> supported(count);
    OPENXR_CHECK(xrEnumerateViewConfigurations(mInstance_, mSystemId_, count, &count, supported.data()),
                 "Failed to enumerate the view configurations")

    // The first one the application wants that the device supports.
    for (const XrViewConfigurationType wanted : mApplicationViewConfigurations_) {
        if (std::find(supported.begin(), supported.end(), wanted) != supported.end()) {
            mViewConfiguration_ = wanted;
            break;
        }
    }
    if (mViewConfiguration_ == XR_VIEW_CONFIGURATION_TYPE_MAX_ENUM) {
        LOG_W("OpenXR: none of the wanted view configurations is supported; using primary stereo");
        mViewConfiguration_ = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    }

    uint32_t viewCount = 0;
    OPENXR_CHECK(xrEnumerateViewConfigurationViews(mInstance_, mSystemId_, mViewConfiguration_, 0, &viewCount, nullptr),
                 "Failed to count the view configuration views")
    mViewConfigurationViews_.assign(viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    OPENXR_CHECK(xrEnumerateViewConfigurationViews(mInstance_, mSystemId_, mViewConfiguration_, viewCount,
                                                   &viewCount, mViewConfigurationViews_.data()),
                 "Failed to enumerate the view configuration views")
    if (mViewConfigurationViews_.empty()) {
        throw std::runtime_error("OpenXR: the view configuration has no views");
    }

    // The rendered eye size: recommended x scale, within the runtime's maximum. All views
    // of a stereo device share one size (view 0's is used).
    const XrViewConfigurationView& view = mViewConfigurationViews_[0];
    const float scale = std::max(mResolutionScale_, 0.1f);
    mEyeWidth_ = std::min(view.maxImageRectWidth, static_cast<uint32_t>(view.recommendedImageRectWidth * scale + 0.5f));
    mEyeHeight_ = std::min(view.maxImageRectHeight, static_cast<uint32_t>(view.recommendedImageRectHeight * scale + 0.5f));
    LOG_I("XR eye buffers: recommended %ux%u, max %ux%u, scale %.2f -> rendering %ux%u",
          view.recommendedImageRectWidth, view.recommendedImageRectHeight,
          view.maxImageRectWidth, view.maxImageRectHeight, scale, mEyeWidth_, mEyeHeight_);
}

void XRSystem::chooseEnvironmentBlendMode() {
    uint32_t count = 0;
    OPENXR_CHECK(xrEnumerateEnvironmentBlendModes(mInstance_, mSystemId_, mViewConfiguration_, 0, &count, nullptr),
                 "Failed to count the environment blend modes")
    std::vector<XrEnvironmentBlendMode> supported(count);
    OPENXR_CHECK(xrEnumerateEnvironmentBlendModes(mInstance_, mSystemId_, mViewConfiguration_, count, &count, supported.data()),
                 "Failed to enumerate the environment blend modes")

    for (const XrEnvironmentBlendMode wanted : mApplicationEnvironmentBlendModes_) {
        if (std::find(supported.begin(), supported.end(), wanted) != supported.end()) {
            mEnvironmentBlendMode_ = wanted;
            break;
        }
    }
    if (mEnvironmentBlendMode_ == XR_ENVIRONMENT_BLEND_MODE_MAX_ENUM) {
        LOG_W("OpenXR: none of the wanted blend modes is supported; using opaque");
        mEnvironmentBlendMode_ = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    }
}

void XRSystem::createSession() {
    // The session is bound to the Vulkan device it renders with, so that comes first. The
    // app takes ownership of it afterwards (see mpGraphicsContext_).
    mpGraphicsContext_ = new GraphicsContextXR(mInstance_, mSystemId_);

    XrSessionCreateInfo createInfo{XR_TYPE_SESSION_CREATE_INFO};
    createInfo.next = mpGraphicsContext_->GetGraphicsBinding();
    createInfo.systemId = mSystemId_;
    const bool created = OPENXR_OK(xrCreateSession(mInstance_, &createInfo, &mSession_), "Failed to create the session");
    if (!created) {
        throw std::runtime_error("OpenXR: could not create the session");
    }
}

void XRSystem::createReferenceSpaces() {
    // Local: the play space (origin where the headset was when the app started).
    XrReferenceSpaceCreateInfo localInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    localInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    localInfo.poseInReferenceSpace = kIdentityPose;
    OPENXR_CHECK(xrCreateReferenceSpace(mSession_, &localInfo, &mLocalSpace_), "Failed to create the local space")

    // View: the head.
    XrReferenceSpaceCreateInfo headInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    headInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    headInfo.poseInReferenceSpace = kIdentityPose;
    OPENXR_CHECK(xrCreateReferenceSpace(mSession_, &headInfo, &mHeadSpace_), "Failed to create the head space")
}

void XRSystem::createSwapchains() {
    // The formats the runtime supports, in its order of preference.
    uint32_t formatCount = 0;
    OPENXR_CHECK(xrEnumerateSwapchainFormats(mSession_, 0, &formatCount, nullptr), "Failed to count the swapchain formats")
    std::vector<int64_t> formats(formatCount);
    OPENXR_CHECK(xrEnumerateSwapchainFormats(mSession_, formatCount, &formatCount, formats.data()),
                 "Failed to enumerate the swapchain formats")

    const int64_t colorFormat = mpGraphicsContext_->SelectColorSwapchainFormat(formats);
    const int64_t depthFormat = mpGraphicsContext_->SelectDepthSwapchainFormat(formats);
    if (colorFormat == 0 || depthFormat == 0) {
        throw std::runtime_error("OpenXR: the runtime offers no usable color/depth swapchain format");
    }

    createSwapchain(mColorSwapchain_, colorFormat,
                    XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT, true);
    createSwapchain(mDepthSwapchain_, depthFormat,
                    XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, false);
}

void XRSystem::createSwapchain(SwapchainInfo& info, int64_t format, XrSwapchainUsageFlags usage, bool isColor) {
    // Multiview: the images are arrays with a layer per view (eye); the stereo render pass
    // draws all layers at once, and each projection view points at its layer through
    // subImage.imageArrayIndex.
    const uint32_t viewCount = getViewCount();

    XrSwapchainCreateInfo createInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    createInfo.usageFlags = usage;
    createInfo.format = format;
    createInfo.sampleCount = mViewConfigurationViews_[0].recommendedSwapchainSampleCount;
    createInfo.width = mEyeWidth_;
    createInfo.height = mEyeHeight_;
    createInfo.faceCount = 1;
    createInfo.arraySize = viewCount;
    createInfo.mipCount = 1;
    const bool created = OPENXR_OK(xrCreateSwapchain(mSession_, &createInfo, &info.swapchain),
                                      isColor ? "Failed to create the color swapchain" : "Failed to create the depth swapchain");
    if (!created) {
        throw std::runtime_error("OpenXR: could not create a swapchain");
    }
    info.swapchainFormat = format;

    // The swapchain's images, and a view of each covering every layer.
    uint32_t imageCount = 0;
    OPENXR_CHECK(xrEnumerateSwapchainImages(info.swapchain, 0, &imageCount, nullptr), "Failed to count the swapchain images")
    XrSwapchainImageBaseHeader* images = mpGraphicsContext_->AllocateSwapchainImageData(
        info.swapchain,
        isColor ? GraphicsContextXR::SwapchainType::COLOR : GraphicsContextXR::SwapchainType::DEPTH,
        imageCount);
    OPENXR_CHECK(xrEnumerateSwapchainImages(info.swapchain, imageCount, &imageCount, images),
                 "Failed to enumerate the swapchain images")

    for (uint32_t i = 0; i < imageCount; ++i) {
        GraphicsContextXR::ImageViewCreateInfo viewInfo{};
        viewInfo.image = mpGraphicsContext_->GetSwapchainImage(info.swapchain, i);
        viewInfo.type = isColor ? GraphicsContextXR::ImageViewCreateInfo::Type::RTV
                                : GraphicsContextXR::ImageViewCreateInfo::Type::DSV;
        viewInfo.view = vk::ImageViewType::e2DArray;
        viewInfo.format = static_cast<vk::Format>(format);
        viewInfo.aspect = isColor ? vk::ImageAspectFlagBits::eColor : vk::ImageAspectFlagBits::eDepth;
        viewInfo.baseMipLevel = 0;
        viewInfo.levelCount = 1;
        viewInfo.baseArrayLayer = 0;
        viewInfo.layerCount = viewCount;
        info.imageViews.push_back(mpGraphicsContext_->CreateImageView(viewInfo));
    }
}

void XRSystem::destroySwapchain(SwapchainInfo& info) {
    if (info.swapchain == XR_NULL_HANDLE) return;
    for (VkImageView& imageView : info.imageViews) {
        mpGraphicsContext_->DestroyImageView(imageView);
    }
    info.imageViews.clear();
    mpGraphicsContext_->FreeSwapchainImageData(info.swapchain);
    OPENXR_CHECK(xrDestroySwapchain(info.swapchain), "Failed to destroy a swapchain")
    info.swapchain = XR_NULL_HANDLE;
}

void XRSystem::pollXrEvents() {
    XrEventDataBuffer eventData{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(mInstance_, &eventData) == XR_SUCCESS) {
        switch (eventData.type) {
            case XR_TYPE_EVENT_DATA_EVENTS_LOST: {
                const auto* lost = reinterpret_cast<const XrEventDataEventsLost*>(&eventData);
                LOG_W("OpenXR: %u events lost", lost->lostEventCount);
                break;
            }
            case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING: {
                LOG_W("OpenXR: the instance is about to be lost; quitting");
                mSessionRunning_ = false;
                mApplicationRunning_ = false;
                break;
            }
            case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED: {
                const auto* changed = reinterpret_cast<const XrEventDataInteractionProfileChanged*>(&eventData);
                if (changed->session == mSession_ && onInteractionProfileChanged) {
                    onInteractionProfileChanged();
                }
                break;
            }
            case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING: {
                // E.g. the user recentred: poses in the local space jump, nothing to redo here.
                LOG_I("OpenXR: reference space change pending");
                break;
            }
            case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
                const auto* changed = reinterpret_cast<const XrEventDataSessionStateChanged*>(&eventData);
                if (changed->session != mSession_) break;
                LOG_I("OpenXR: session state -> %s", sessionStateName(changed->state));

                if (changed->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO};
                    beginInfo.primaryViewConfigurationType = mViewConfiguration_;
                    if (OPENXR_OK(xrBeginSession(mSession_, &beginInfo), "Failed to begin the session")) {
                        mSessionRunning_ = true;
                    }
                } else if (changed->state == XR_SESSION_STATE_STOPPING) {
                    OPENXR_CHECK(xrEndSession(mSession_), "Failed to end the session")
                    mSessionRunning_ = false;
                } else if (changed->state == XR_SESSION_STATE_EXITING ||
                           changed->state == XR_SESSION_STATE_LOSS_PENDING) {
                    // Exiting: the user quit. Loss pending: the runtime is going away; an
                    // app could try to make a new instance and session, this one just quits.
                    mSessionRunning_ = false;
                    mApplicationRunning_ = false;
                }
                mSessionState_ = changed->state;
                break;
            }
            default:
                break;
        }
        eventData = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

} // namespace clay

#endif // CLAY_PLATFORM_XR
