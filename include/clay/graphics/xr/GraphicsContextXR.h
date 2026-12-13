#pragma once
#ifdef CLAY_PLATFORM_XR
// standard lib
#include <array>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
// third party
#include <android_native_app_glue.h>
#include <glm/glm.hpp>
// clay
#include "clay/graphics/common/BaseGraphicsContext.h"
#include "clay/graphics/common/UniformBuffer.h"
#include "clay/utils/xr/UtilsXR.h"

namespace clay {

// The Vulkan side of an OpenXR session: the instance and device the runtime asks for, the
// swapchain images it hands out, and the frame's single command buffer (one submit per
// frame, both eyes drawn in one multiview pass).
class GraphicsContextXR : public BaseGraphicsContext {
public:
    // Camera uniform layout for multiview rendering (mWorldLockedCameraUniform_ /
    // mHeadLockedCameraUniform_): one view and projection per eye, which shaders index
    // with gl_ViewIndex (GL_EXT_multiview).
    struct StereoCamera {
        glm::mat4 view[2];
        glm::mat4 proj[2];
    };

    enum class SwapchainType : uint8_t {
        COLOR,
        DEPTH
    };

    struct ImageViewCreateInfo {
        vk::Image image;
        enum class Type : uint8_t {
            RTV, //  Render Target View
            DSV, // Depth Stencil View
            SRV, //  Shader Resource View
            UAV // Unordered Access View
        } type;
        vk::ImageViewType view;
        vk::Format format;
        vk::ImageAspectFlagBits aspect;
        uint32_t baseMipLevel;
        uint32_t levelCount;
        uint32_t baseArrayLayer;
        uint32_t layerCount;
    };

    // Creates the Vulkan instance and device OpenXR requires for this system (the session
    // is then created with GetGraphicsBinding()).
    GraphicsContextXR(XrInstance xrInstance, XrSystemId systemId);

    ~GraphicsContextXR();

    // The main (eye) render pass. viewCount > 1 makes it a multiview pass: every draw is
    // broadcast to that many array layers of the attachments (one per eye). Attachments are
    // cleared on load. The formats are VkFormats, as OpenXR passes them (int64_t).
    void CreateRenderPass(const std::vector<int64_t>& colorFormats, int64_t depthFormat,
                          uint32_t viewCount = 1);

    // The first of the runtime's formats (in its order of preference) that the engine can
    // render to; 0 if there is none.
    int64_t SelectColorSwapchainFormat(const std::vector<int64_t>& formats);

    int64_t SelectDepthSwapchainFormat(const std::vector<int64_t>& formats);

    const XrGraphicsBindingVulkanKHR* GetGraphicsBinding();

    // Storage for a swapchain's images, for xrEnumerateSwapchainImages to fill.
    XrSwapchainImageBaseHeader* AllocateSwapchainImageData(XrSwapchain swapchain, SwapchainType type, uint32_t count);

    void FreeSwapchainImageData(XrSwapchain swapchain);

    VkImage GetSwapchainImage(XrSwapchain swapchain, uint32_t index);

    // Waits for the previous frame's submission, then starts recording cmdBuffer. Call
    // before touching any per-frame CPU data the GPU reads (uniforms, bone palettes).
    void BeginRendering();

    // Ends and submits cmdBuffer (signals `fence`). Does not wait for the GPU.
    void EndRendering();

    // Begins the main render pass on these swapchain image views (ending any pass still
    // open), cleared to the given values, with the viewport and scissor set to the whole
    // image. EndRendering() ends it.
    void BeginMainRenderPass(VkImageView colorView, VkImageView depthStencilView,
                             uint32_t width, uint32_t height,
                             const std::array<float, 4>& clearColor = {0.0f, 0.0f, 0.0f, 1.0f},
                             float clearDepth = 1.0f);

    vk::ImageView CreateImageView(const ImageViewCreateInfo& imageViewCI);

    void DestroyImageView(VkImageView& imageView);

    // The frame's command buffer (recording between BeginRendering and EndRendering) and
    // the fence its submission signals.
    vk::CommandBuffer cmdBuffer{};
    vk::Fence fence{};
    // True while a render pass is open on cmdBuffer (offscreen targets set it too).
    bool inRenderPass = false;

    // The pass ImGui builds its pipeline against (AppXR's ImGui panel target).
    VkRenderPass imguiRenderPass = VK_NULL_HANDLE;

    // Per-eye view/projection for world content and for head-locked content; AppXR fills
    // them each frame.
    std::unique_ptr<UniformBuffer> mWorldLockedCameraUniform_;
    std::unique_ptr<UniformBuffer> mHeadLockedCameraUniform_;

private:
    void loadXrVulkanFunctions(XrInstance xrInstance);
    std::vector<std::string> getInstanceExtensionsForOpenXR(XrInstance xrInstance, XrSystemId systemId);
    std::vector<std::string> getDeviceExtensionsForOpenXR(XrInstance xrInstance, XrSystemId systemId);
    bool checkValidationLayerSupport();
    void setupDebugMessenger();
    void destroyFramebuffersUsing(VkImageView imageView);

    static VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
        VkDebugUtilsMessageTypeFlagsEXT messageType,
        const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
        void* pUserData);
    static void populateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& createInfo);

    VkDebugUtilsMessengerEXT mDebugMessenger_ = VK_NULL_HANDLE;

    uint32_t mQueueFamilyIndex_ = 0xFFFFFFFF;
    uint32_t mQueueIndex_ = 0xFFFFFFFF;

    // Kept alive for the instance / device create infos, which point into them.
    std::vector<std::string> mInstanceExtensionNames_;
    std::vector<std::string> mDeviceExtensionNames_;

    PFN_xrGetVulkanGraphicsRequirementsKHR xrGetVulkanGraphicsRequirementsKHR = nullptr;
    PFN_xrGetVulkanInstanceExtensionsKHR xrGetVulkanInstanceExtensionsKHR = nullptr;
    PFN_xrGetVulkanDeviceExtensionsKHR xrGetVulkanDeviceExtensionsKHR = nullptr;
    PFN_xrGetVulkanGraphicsDeviceKHR xrGetVulkanGraphicsDeviceKHR = nullptr;
    XrGraphicsBindingVulkanKHR mGraphicsBinding_{};

    std::unordered_map<XrSwapchain, std::pair<SwapchainType, std::vector<XrSwapchainImageVulkanKHR>>> mSwapchainImages_;

    // Main-pass framebuffers, one per (color view, depth view) pair the swapchains hand out:
    // made on first use and reused every frame after.
    std::map<std::pair<VkImageView, VkImageView>, vk::Framebuffer> mFramebuffers_;

    uint32_t mViewCount_ = 1; // views per render pass (2 = multiview stereo)
};

} // namespace clay

#endif // CLAY_PLATFORM_XR
