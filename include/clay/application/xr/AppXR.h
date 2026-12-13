#pragma once
#ifdef CLAY_PLATFORM_XR
// standard lib
#include <chrono>
#include <filesystem>
#include <list>
#include <memory>
// clay
#include "clay/application/common/BaseApp.h"
#include "clay/application/common/BaseScene.h"
#include "clay/application/xr/InputHandlerXR.h"
#include "clay/application/xr/XRSystem.h"
#include "clay/graphics/xr/GraphicsContextXR.h"
#include "clay/graphics/xr/PanelRenderTargetXR.h"
#include "clay/utils/xr/UtilsXR.h"

namespace clay {

// An XR application: the frame loop (OpenXR frame timing, both eyes drawn in one multiview
// pass), controller input and the scene stack, on top of an initialised XRSystem.
class AppXR : public BaseApp {
public:
    // Takes ownership of the graphics context xrSystem created. Files are read from the
    // APK's assets (Resources::setFileLoader) unless the app sets another loader.
    AppXR(XRSystem* system);

    virtual ~AppXR() = default;

    virtual void initialize();

    // The main loop: returns when the OS or the runtime asks the app to quit, with OpenXR
    // already shut down (XRSystem::finalize). End android_main with
    // android::Lifecycle::exitProcess() after it.
    void Run();

    void setScene(BaseScene* newScene);

    InputHandlerXR& getInputHandler();

    // This frame's world-locked proj * view for eye 0 (left) / 1 (right). Valid during the
    // scene's render() (set just before it), e.g. for EntityManager::setCullingViewProj.
    const glm::mat4& getEyeViewProj(uint32_t eye) const { return mEyeViewProj_[eye < 2 ? eye : 1]; }

    AAssetManager* getAssetManager();

    // A file / an image (decoded to RGBA8) from the APK's assets.
    utils::FileData loadFileToMemory(const std::filesystem::path& filePath);

    utils::ImageData loadImageFileToMemory(const std::filesystem::path& filePath);

    //private:

    virtual void CreateResources();

    // Called when the app starts or stops rendering: the XR session running AND the activity
    // resumed (it stops when the headset is taken off or the app leaves the foreground).
    // A place to pause/resume audio and the like.
    virtual void onSessionRunningChanged(bool running) {}

    void RenderFrame();

    bool RenderLayer(XRSystem::RenderLayerInfo &renderLayerInfo);

    void InitImguiRender();

public:
//private:

    std::list<std::unique_ptr<BaseScene>> mScenes_;

    InputHandlerXR mInputHandler_;
    // imgui: drawn each frame into this offscreen target, shown in the scene on a panel
    // (materials sample imguiImageView).
    PanelRenderTargetXR mImguiTarget_;
    vk::ImageView imguiImageView;
    // false: no ImGui panel (no full-size target, no per-frame GUI pass, scenes' renderGUI
    // isn't called) - for apps whose UI is UiComponentXR (RmlUi). Set before Run().
    bool mImguiPanelEnabled_ = true;

    uint32_t imguiWidth = 4128;
    uint32_t imguiHeight = 2208;
    XRSystem* mXRSystem_ = nullptr;
    // When the previous frame's scene update ran (for the dt scenes get).
    std::chrono::steady_clock::time_point mLastFrameTime_{};
    glm::mat4 mEyeViewProj_[2]{glm::mat4(1.0f), glm::mat4(1.0f)};

};

} // namespace clay

#endif // CLAY_PLATFORM_XR
