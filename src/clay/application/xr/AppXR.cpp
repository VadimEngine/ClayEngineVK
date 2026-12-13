#ifdef CLAY_PLATFORM_XR
// class
#include "clay/application/xr/AppXR.h"
// standard lib
#include <algorithm>
#include <array>
#include <chrono>
// clay
#include "clay/application/common/Resources.h"
#include "clay/gui/xr/ImGuiComponentXR.h"
#include "clay/gui/xr/UiComponentXR.h"
#include "clay/utils/android/AndroidAssets.h"
#include "clay/utils/common/Logger.h"

namespace clay {

AppXR::AppXR(XRSystem* xrSystem)
    : BaseApp(xrSystem->mpGraphicsContext_) {
    mXRSystem_ = xrSystem;
    // Files come from the APK's assets unless the app sets another loader.
    Resources::setFileLoader([this](const std::string& path) { return loadFileToMemory(path); });
}

void AppXR::initialize() {}

void AppXR::Run() {
    mInputHandler_.initialize(
        mXRSystem_->getInstance(), mXRSystem_->getSession(), mXRSystem_->getLocalSpace(), mXRSystem_->getHeadSpace()
    );
    mXRSystem_->onInteractionProfileChanged = [this] { mInputHandler_.recordCurrentBindings(); };

    InitImguiRender();
    ImGuiComponentXR::gGraphicsContext_ = mpGraphicsContext_.get();
    ImGuiComponentXR::initialize(mXRSystem_->getLifecycle().getWindow());
    CreateResources();

    bool wasActive = false;
    while (mXRSystem_->isApplicationRunning()) {
        mXRSystem_->pollEvents();
        const bool active = mXRSystem_->isApplicationRunning() && mXRSystem_->shouldRender();
        if (active != wasActive) {
            wasActive = active;
            onSessionRunningChanged(active);
        }
        if (active) {
            RenderFrame();
        }
    }
    mXRSystem_->onInteractionProfileChanged = nullptr;

    // The app is quitting: release OpenXR (session, swapchains, instance) while the Vulkan
    // device they were made on is still alive.
    mXRSystem_->finalize();
}

AAssetManager* AppXR::getAssetManager() {
    return mXRSystem_->getLifecycle().getAssetManager();
}

void AppXR::setScene(BaseScene* newScene) {
    mScenes_.emplace_back(newScene);
}

InputHandlerXR& AppXR::getInputHandler() {
    return mInputHandler_;
}

utils::FileData AppXR::loadFileToMemory(const std::filesystem::path& filePath) {
    return android::loadAssetFile(getAssetManager(), filePath);
}

utils::ImageData AppXR::loadImageFileToMemory(const std::filesystem::path& filePath) {
    return android::loadAssetImage(getAssetManager(), filePath);
}

void AppXR::CreateResources() {}

void AppXR::RenderFrame() {
    const XrSession session = mXRSystem_->getSession();

    // Wait for the runtime's go (this paces the app to the display) and get the time the
    // frame will be shown, which everything in it is predicted for.
    XrFrameState frameState{XR_TYPE_FRAME_STATE};
    XrFrameWaitInfo frameWaitInfo{XR_TYPE_FRAME_WAIT_INFO};
    if (XR_FAILED(xrWaitFrame(session, &frameWaitInfo, &frameState))) {
        return; // e.g. the session was lost: the next pollEvents() deals with it
    }

    XrFrameBeginInfo frameBeginInfo{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(xrBeginFrame(session, &frameBeginInfo))) {
        return;
    }

    XRSystem::RenderLayerInfo renderLayerInfo;
    renderLayerInfo.predictedDisplayTime = frameState.predictedDisplayTime;

    // Render only if the session shows frames and the runtime wants one; a begun frame must
    // still be ended, with no layers.
    if (mXRSystem_->isSessionActive() && frameState.shouldRender && !mScenes_.empty()) {
        mInputHandler_.pollActions(frameState.predictedDisplayTime);
        if (RenderLayer(renderLayerInfo)) {
            renderLayerInfo.layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&renderLayerInfo.layerProjection));
        }
    }

    XrFrameEndInfo frameEndInfo{XR_TYPE_FRAME_END_INFO};
    frameEndInfo.displayTime = frameState.predictedDisplayTime;
    frameEndInfo.environmentBlendMode = mXRSystem_->getEnvironmentBlendMode();
    frameEndInfo.layerCount = static_cast<uint32_t>(renderLayerInfo.layers.size());
    frameEndInfo.layers = renderLayerInfo.layers.data();
    xrEndFrame(session, &frameEndInfo);
}

bool AppXR::RenderLayer(XRSystem::RenderLayerInfo &renderLayerInfo) {
    // Where the eyes will be at the display time, in the play space.
    std::vector<XrView> views(mXRSystem_->getViewCount(), {XR_TYPE_VIEW});

    XrViewState viewState{XR_TYPE_VIEW_STATE};
    XrViewLocateInfo viewLocateInfo{XR_TYPE_VIEW_LOCATE_INFO};
    viewLocateInfo.viewConfigurationType = mXRSystem_->getViewConfiguration();
    viewLocateInfo.displayTime = renderLayerInfo.predictedDisplayTime;
    viewLocateInfo.space = mXRSystem_->getLocalSpace();
    uint32_t viewCount = 0;
    const XrResult result = xrLocateViews(
        mXRSystem_->getSession(),
        &viewLocateInfo,
        &viewState,
        static_cast<uint32_t>(views.size()), &viewCount, views.data()
    );
    if (result != XR_SUCCESS) {
        LOG_W("OpenXR: failed to locate the views (%s)", xr::resultString(result));
        return false;
    }

    GraphicsContextXR& gfx = *mXRSystem_->mpGraphicsContext_;

    // One command buffer and one submit per frame. BeginRendering() waits for the previous
    // frame's GPU work - the only CPU wait in the frame - so everything below (scene
    // switches, scene update writing uniforms/bone palettes, the camera uniforms) can safely
    // rewrite data the GPU reads. The GPU then runs this frame while the CPU goes on to
    // xrEndFrame / xrWaitFrame of the next one.
    gfx.BeginRendering();
    vk::CommandBuffer cmd = gfx.cmdBuffer;

    if (mScenes_.size() > 1) {
        mScenes_.erase(mScenes_.begin(), std::prev(mScenes_.end()));
        mScenes_.front()->initialize();
    }
    // Real frame time (seconds, capped so a stall or a resume isn't one giant step).
    float dt = 0.0f;
    {
        const auto now = std::chrono::steady_clock::now();
        if (mLastFrameTime_.time_since_epoch().count() != 0) {
            dt = std::min(std::chrono::duration<float>(now - mLastFrameTime_).count(), 0.1f);
        }
        mLastFrameTime_ = now;
    }
    mScenes_.front()->update(dt);

    // --- GUI panels: each drawn into its offscreen target (mips rebuilt), sampled below ---
    if (mImguiPanelEnabled_) {
        mImguiTarget_.begin(cmd);
        mScenes_.front()->renderGUI(cmd);
        mImguiTarget_.end(cmd);
    }

    UiComponentXR::render(cmd); // the RmlUi panel, if one is loaded

    // --- Offscreen passes the scene needs before the main pass (e.g. a shadow map) ---------
    mScenes_.front()->renderShadowPass(cmd);

    // --- Scene: both eyes in one multiview pass -------------------------------------------
    // One layered swapchain (layer i = view i); see XRSystem::createSwapchain.
    const XRSystem::SwapchainInfo& colorSwapchain = mXRSystem_->getColorSwapchain();
    const XRSystem::SwapchainInfo& depthSwapchain = mXRSystem_->getDepthSwapchain();

    uint32_t colorImageIndex = 0;
    uint32_t depthImageIndex = 0;
    XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    xrAcquireSwapchainImage(colorSwapchain.swapchain, &acquireInfo, &colorImageIndex);
    xrAcquireSwapchainImage(depthSwapchain.swapchain, &acquireInfo, &depthImageIndex);

    XrSwapchainImageWaitInfo waitInfo = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    waitInfo.timeout = XR_INFINITE_DURATION;
    xrWaitSwapchainImage(colorSwapchain.swapchain, &waitInfo);
    xrWaitSwapchainImage(depthSwapchain.swapchain, &waitInfo);

    const uint32_t width = mXRSystem_->mEyeWidth_;
    const uint32_t height = mXRSystem_->mEyeHeight_;

    // Per-eye camera matrices, all written once; shaders pick theirs with gl_ViewIndex.
    const Camera* pCamera = mScenes_.front()->getFocusCamera();
    GraphicsContextXR::StereoCamera worldLockedUniform{};
    GraphicsContextXR::StereoCamera headLockedUniform{};
    const uint32_t stereoViews = std::min<uint32_t>(viewCount, 2);
    renderLayerInfo.layerProjectionViews.assign(stereoViews, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
    for (uint32_t i = 0; i < stereoViews; i++) {
        XrCompositionLayerProjectionView& projectionView = renderLayerInfo.layerProjectionViews[i];
        projectionView.pose = views[i].pose;
        projectionView.fov = views[i].fov;
        projectionView.subImage.swapchain = colorSwapchain.swapchain;
        projectionView.subImage.imageRect.offset = {0, 0};
        projectionView.subImage.imageRect.extent = {static_cast<int32_t>(width), static_cast<int32_t>(height)};
        projectionView.subImage.imageArrayIndex = i; // this eye's layer

        const glm::mat4 proj = utils::computeProjectionMatrix(views[i].fov, pCamera->getNear(), pCamera->getFar());
        worldLockedUniform.view[i] = utils::computeWorldLockViewMatrix(
            views[i].pose,
            pCamera->getPosition(),
            pCamera->getOrientation(),
            mInputHandler_.getHeadPose()
        );
        worldLockedUniform.proj[i] = proj;
        mEyeViewProj_[i] = proj * worldLockedUniform.view[i];
        headLockedUniform.view[i] = utils::computeHeadLockViewMatrix(views[i].pose);
        headLockedUniform.proj[i] = proj;
    }
    if (stereoViews == 1) mEyeViewProj_[1] = mEyeViewProj_[0];
    gfx.mWorldLockedCameraUniform_->setData(&worldLockedUniform, sizeof(worldLockedUniform));
    gfx.mHeadLockedCameraUniform_->setData(&headLockedUniform, sizeof(headLockedUniform));

    // VR: a background color. AR (passthrough blend): black.
    const std::array<float, 4> clearColor =
        (mXRSystem_->getEnvironmentBlendMode() == XR_ENVIRONMENT_BLEND_MODE_OPAQUE)
            ? std::array<float, 4>{0.17f, 0.17f, 0.17f, 1.0f}
            : std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f};

    gfx.BeginMainRenderPass(colorSwapchain.imageViews[colorImageIndex], depthSwapchain.imageViews[depthImageIndex],
                            width, height, clearColor, 1.0f);

    mScenes_.front()->render(cmd);

    // Submit (no CPU wait), then hand the images back: the compositor's reads are ordered
    // after our submission on the same queue.
    gfx.EndRendering();
    XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(colorSwapchain.swapchain, &releaseInfo);
    xrReleaseSwapchainImage(depthSwapchain.swapchain, &releaseInfo);

    // The projection layer xrEndFrame() shows.
    renderLayerInfo.layerProjection.layerFlags =
        XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
        XR_COMPOSITION_LAYER_CORRECT_CHROMATIC_ABERRATION_BIT;
    renderLayerInfo.layerProjection.space = mXRSystem_->getLocalSpace();
    renderLayerInfo.layerProjection.viewCount = static_cast<uint32_t>(renderLayerInfo.layerProjectionViews.size());
    renderLayerInfo.layerProjection.views = renderLayerInfo.layerProjectionViews.data();

    return true;
}

void AppXR::InitImguiRender() {
    // The GUI pass is recorded into the frame's command buffer (see RenderLayer).
    // Disabled: a token target, only so ImGui (still initialised) has a render pass.
    const uint32_t width = mImguiPanelEnabled_ ? imguiWidth : 16;
    const uint32_t height = mImguiPanelEnabled_ ? imguiHeight : 16;
    mImguiTarget_.create(*mpGraphicsContext_, width, height, {0.0f, 0.0f, 0.0f, 1.0f});
    imguiImageView = mImguiTarget_.getSampledView();
    // ImGui builds its pipeline against this pass.
    mXRSystem_->mpGraphicsContext_->imguiRenderPass = mImguiTarget_.getRenderPass();
}

} // namespace clay

#endif // CLAY_PLATFORM_XR
