#pragma once
#ifdef CLAY_PLATFORM_XR
// standard lib
#include <functional>
#include <string>
#include <vector>
// clay
#include "clay/application/android/AndroidLifecycle.h"
#include "clay/utils/xr/OpenXR.h"

namespace clay {

class GraphicsContextXR;

// The OpenXR side of an XR app: the instance, the session and its state, the reference
// spaces and the eye swapchains. Everything Android (the activity's lifecycle, its event
// queue, its assets) is android::Lifecycle's job - see getLifecycle().
//
//   clay::XRSystem xrSystem(androidApp);
//   xrSystem.mResolutionScale_ = 1.3f;   // optional settings, before initialize()
//   xrSystem.initialize();
//   MyApp app(&xrSystem);                // a clay::AppXR
//   app.Run();
//   clay::android::Lifecycle::exitProcess();
class XRSystem {
public:
    // One swapchain whose images are arrays with a layer per view (eye): the stereo render
    // pass draws both at once (multiview).
    struct SwapchainInfo {
        XrSwapchain swapchain = XR_NULL_HANDLE;
        int64_t swapchainFormat = 0; // a VkFormat
        std::vector<VkImageView> imageViews; // one per swapchain image, all layers
    };

    struct RenderLayerInfo {
        XrTime predictedDisplayTime = 0;
        std::vector<XrCompositionLayerBaseHeader*> layers;
        XrCompositionLayerProjection layerProjection = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        std::vector<XrCompositionLayerProjectionView> layerProjectionViews;
    };

    explicit XRSystem(android_app* pAndroidApp);

    // Starts OpenXR: loader, instance, system, session (with the Vulkan graphics context it
    // needs), reference spaces and swapchains. Returns once the activity has its window.
    void initialize();

    // Destroys what initialize() made (not the graphics context, which the app owns): the
    // swapchains, spaces, session and instance. Call once the app has stopped rendering and
    // while the graphics context is still alive. Safe to call twice.
    void finalize();

    // Handles the waiting Android and OpenXR events (lifecycle changes, session state).
    // Sleeps instead of spinning while there is nothing to render. Once per main-loop turn.
    void pollEvents();

    // False once the OS or the runtime has asked the app to quit.
    bool isApplicationRunning() const { return mApplicationRunning_; }
    // True between xrBeginSession and xrEndSession.
    bool isSessionRunning() const { return mSessionRunning_; }
    // Whether frames should be rendered now: the session runs and the activity is in the
    // foreground. (While it is paused the runtime makes xrWaitFrame return at once, so
    // rendering then would spin the CPU/GPU flat out for frames nobody sees.)
    bool shouldRender() const { return mSessionRunning_ && mLifecycle_.isResumed(); }
    // Whether the session is in a state that shows frames (synchronised, visible, focused).
    bool isSessionActive() const;

    android::Lifecycle& getLifecycle() { return mLifecycle_; }
    const android::Lifecycle& getLifecycle() const { return mLifecycle_; }

    XrInstance getInstance() const { return mInstance_; }
    XrSession getSession() const { return mSession_; }
    XrSpace getLocalSpace() const { return mLocalSpace_; }
    XrSpace getHeadSpace() const { return mHeadSpace_; }
    XrViewConfigurationType getViewConfiguration() const { return mViewConfiguration_; }
    uint32_t getViewCount() const { return static_cast<uint32_t>(mViewConfigurationViews_.size()); }
    XrEnvironmentBlendMode getEnvironmentBlendMode() const { return mEnvironmentBlendMode_; }
    const SwapchainInfo& getColorSwapchain() const { return mColorSwapchain_; }
    const SwapchainInfo& getDepthSwapchain() const { return mDepthSwapchain_; }

    // ---- settings: set before initialize() ------------------------------------------------
    // Shown by the runtime (e.g. in its performance overlay).
    std::string mApplicationName_ = "ClayEngineVK XR";
    // Eye-buffer resolution: the runtime's recommended size times this, clamped to its
    // maximum. > 1 supersamples (sharper text and edges, more GPU).
    float mResolutionScale_ = 1.0f;
    // In order of preference; the first one the device supports is used.
    std::vector<XrViewConfigurationType> mApplicationViewConfigurations_ = {
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_MONO};
    std::vector<XrEnvironmentBlendMode> mApplicationEnvironmentBlendModes_ = {
        XR_ENVIRONMENT_BLEND_MODE_OPAQUE, XR_ENVIRONMENT_BLEND_MODE_ADDITIVE};

    // ---- results of initialize() ----------------------------------------------------------
    // The per-eye size actually rendered.
    uint32_t mEyeWidth_ = 0;
    uint32_t mEyeHeight_ = 0;

    // The Vulkan context the session renders with. The session cannot exist without it, so
    // XRSystem creates it (in initialize()); the app (clay::BaseApp, through clay::AppXR)
    // then takes ownership and destroys it. This pointer stays valid for the app's lifetime.
    GraphicsContextXR* mpGraphicsContext_ = nullptr;

    // Called when the active controllers change (XrEventDataInteractionProfileChanged).
    std::function<void()> onInteractionProfileChanged;

private:
    void initializeLoader();
    void createInstance();
    void createDebugMessenger();
    void logRuntime();
    void querySystem();
    void chooseViewConfiguration();
    void chooseEnvironmentBlendMode();
    void createSession();
    void createReferenceSpaces();
    void createSwapchains();
    void createSwapchain(SwapchainInfo& info, int64_t format, XrSwapchainUsageFlags usage, bool isColor);
    void destroySwapchain(SwapchainInfo& info);
    void pollXrEvents();

    android::Lifecycle mLifecycle_;

    XrInstance mInstance_ = XR_NULL_HANDLE;
    std::vector<std::string> mActiveInstanceExtensions_;
    XrDebugUtilsMessengerEXT mDebugMessenger_ = XR_NULL_HANDLE;

    XrSystemId mSystemId_ = XR_NULL_SYSTEM_ID;

    XrSession mSession_ = XR_NULL_HANDLE;
    XrSessionState mSessionState_ = XR_SESSION_STATE_UNKNOWN;
    bool mApplicationRunning_ = true;
    bool mSessionRunning_ = false;

    XrViewConfigurationType mViewConfiguration_ = XR_VIEW_CONFIGURATION_TYPE_MAX_ENUM;
    std::vector<XrViewConfigurationView> mViewConfigurationViews_;
    XrEnvironmentBlendMode mEnvironmentBlendMode_ = XR_ENVIRONMENT_BLEND_MODE_MAX_ENUM;

    XrSpace mLocalSpace_ = XR_NULL_HANDLE;
    XrSpace mHeadSpace_ = XR_NULL_HANDLE;

    SwapchainInfo mColorSwapchain_;
    SwapchainInfo mDepthSwapchain_;
};

} // namespace clay

#endif // CLAY_PLATFORM_XR
