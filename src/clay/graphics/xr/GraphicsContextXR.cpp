#ifdef CLAY_PLATFORM_XR
// class
#include "clay/graphics/xr/GraphicsContextXR.h"
// standard lib
#include <algorithm>
#include <cstring>
#include <sstream>
#include <stdexcept>
// clay
#include "clay/utils/common/Logger.h"

namespace clay {

namespace {

// Vulkan validation layers + debug messenger: Debug builds only (as GraphicsContextDesktop).
// Release / RelWithDebInfo (NDEBUG) skip them - they cost a lot of CPU every frame. Set it
// to false by hand to profile a Debug build, or when using RenderDoc.
#ifdef NDEBUG
const bool kEnableValidation = false;
#else
const bool kEnableValidation = true;
#endif

const std::vector<const char*> kValidationLayers = {
    "VK_LAYER_KHRONOS_validation"
};

// The formats the engine can render the eyes to, best first. VkFormats, as int64_t because
// that is how OpenXR lists a runtime's swapchain formats.
const std::vector<int64_t> kColorSwapchainFormats = {
    VK_FORMAT_B8G8R8A8_SRGB,
    VK_FORMAT_R8G8B8A8_SRGB,
    VK_FORMAT_B8G8R8A8_UNORM,
    VK_FORMAT_R8G8B8A8_UNORM
};
const std::vector<int64_t> kDepthSwapchainFormats = {
    VK_FORMAT_D24_UNORM_S8_UINT,
};

// The first of the runtime's formats (its order of preference) that is in `supported`.
int64_t selectFormat(const std::vector<int64_t>& runtimeFormats, const std::vector<int64_t>& supported) {
    const auto it = std::find_first_of(runtimeFormats.begin(), runtimeFormats.end(), supported.begin(), supported.end());
    return it == runtimeFormats.end() ? 0 : *it;
}

// OpenXR returns its required extensions as one space-separated string.
std::vector<std::string> splitBySpace(const std::vector<char>& names) {
    std::stringstream stream(names.data());
    std::vector<std::string> result;
    std::string name;
    while (std::getline(stream, name, ' ')) {
        if (!name.empty()) result.push_back(name);
    }
    return result;
}

} // namespace

VKAPI_ATTR VkBool32 VKAPI_CALL GraphicsContextXR::debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
    VkDebugUtilsMessageTypeFlagsEXT /*messageType*/,
    const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
    void* /*pUserData*/) {
    if (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        LOG_E("validation layer: %s", pCallbackData->pMessage);
    } else {
        LOG_W("validation layer: %s", pCallbackData->pMessage);
    }
    return VK_FALSE;
}

void GraphicsContextXR::populateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& createInfo) {
    createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    createInfo.pfnUserCallback = debugCallback;
}

bool GraphicsContextXR::checkValidationLayerSupport() {
    // None found usually means the validation .so files are not packaged in the APK (they
    // belong in the app's src/debug/jniLibs).
    uint32_t layerCount = 0;
    vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
    std::vector<VkLayerProperties> availableLayers(layerCount);
    vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());

    for (const char* layerName : kValidationLayers) {
        const bool found = std::any_of(availableLayers.begin(), availableLayers.end(), [&](const VkLayerProperties& layer) {
            return std::strcmp(layerName, layer.layerName) == 0;
        });
        if (!found) return false;
    }
    return true;
}

int64_t GraphicsContextXR::SelectColorSwapchainFormat(const std::vector<int64_t>& formats) {
    const int64_t format = selectFormat(formats, kColorSwapchainFormats);
    if (format == 0) LOG_E("No supported color swapchain format");
    return format;
}

int64_t GraphicsContextXR::SelectDepthSwapchainFormat(const std::vector<int64_t>& formats) {
    const int64_t format = selectFormat(formats, kDepthSwapchainFormats);
    if (format == 0) LOG_E("No supported depth swapchain format");
    return format;
}

GraphicsContextXR::GraphicsContextXR(XrInstance xrInstance, XrSystemId systemId) {
    // Validation is a development aid: without its layers (not packaged in the APK), carry
    // on without it rather than refuse to start.
    const bool validation = kEnableValidation && checkValidationLayerSupport();
    if (kEnableValidation && !validation) {
        LOG_W("Vulkan validation layers requested but not available; continuing without them");
    }

    // ---- instance -------------------------------------------------------------------------
    loadXrVulkanFunctions(xrInstance);

    XrGraphicsRequirementsVulkanKHR graphicsRequirements{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
    OPENXR_CHECK(
        xrGetVulkanGraphicsRequirementsKHR(xrInstance, systemId, &graphicsRequirements),
        "Failed to get Graphics Requirements for Vulkan."
    )

    vk::ApplicationInfo applicationInfo;
    applicationInfo.pApplicationName = "ClayEngineVK XR";
    applicationInfo.applicationVersion = 1;
    applicationInfo.pEngineName = "ClayEngineVK";
    applicationInfo.engineVersion = 1;
    // Multiview (both eyes in one pass) is core in Vulkan 1.1: ask for at least that.
    {
        uint32_t major = XR_VERSION_MAJOR(graphicsRequirements.minApiVersionSupported);
        uint32_t minor = XR_VERSION_MINOR(graphicsRequirements.minApiVersionSupported);
        if (major < 1 || (major == 1 && minor < 1)) {
            major = 1;
            minor = 1;
        }
        applicationInfo.apiVersion = VK_MAKE_VERSION(major, minor, 0);
    }

    // The extensions OpenXR needs, of those this Vulkan has.
    const std::vector<vk::ExtensionProperties> availableInstanceExtensions = vk::enumerateInstanceExtensionProperties();
    for (const std::string& wanted : getInstanceExtensionsForOpenXR(xrInstance, systemId)) {
        const bool available = std::any_of(availableInstanceExtensions.begin(), availableInstanceExtensions.end(),
            [&](const vk::ExtensionProperties& e) { return wanted == e.extensionName.data(); });
        if (available) mInstanceExtensionNames_.push_back(wanted);
    }
    if (validation) {
        mInstanceExtensionNames_.emplace_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME); // for the messenger
    }
    std::vector<const char*> instanceExtensions;
    for (const std::string& name : mInstanceExtensionNames_) instanceExtensions.push_back(name.c_str());
    const std::vector<const char*> instanceLayers = validation ? kValidationLayers : std::vector<const char*>{};

    vk::InstanceCreateInfo instanceCI;
    // Also reports problems in instance creation itself. Outlives createInstance below.
    VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
    if (validation) {
        populateDebugMessengerCreateInfo(debugCreateInfo);
        instanceCI.pNext = &debugCreateInfo;
    }
    instanceCI.pApplicationInfo = &applicationInfo;
    instanceCI.enabledLayerCount = static_cast<uint32_t>(instanceLayers.size());
    instanceCI.ppEnabledLayerNames = instanceLayers.data();
    instanceCI.enabledExtensionCount = static_cast<uint32_t>(instanceExtensions.size());
    instanceCI.ppEnabledExtensionNames = instanceExtensions.data();
    mInstance_ = vk::createInstance(instanceCI);

    if (validation) {
        setupDebugMessenger();
    }

    // ---- physical device: the one OpenXR renders to -----------------------------------------
    const std::vector<vk::PhysicalDevice> physicalDevices = mInstance_.enumeratePhysicalDevices();
    VkPhysicalDevice physicalDeviceFromXR = VK_NULL_HANDLE;
    OPENXR_CHECK(
        xrGetVulkanGraphicsDeviceKHR(xrInstance, systemId, mInstance_, &physicalDeviceFromXR),
        "Failed to get Graphics Device for Vulkan."
    )
    const auto found = std::find(physicalDevices.begin(), physicalDevices.end(), vk::PhysicalDevice(physicalDeviceFromXR));
    if (found != physicalDevices.end()) {
        mPhysicalDevice_ = *found;
    } else {
        LOG_E("Vulkan: failed to find OpenXR's physical device; using the first one");
        mPhysicalDevice_ = physicalDevices.at(0);
    }

    // ---- device ---------------------------------------------------------------------------
    const std::vector<vk::QueueFamilyProperties> queueFamilies = mPhysicalDevice_.getQueueFamilyProperties();
    for (size_t i = 0; i < queueFamilies.size(); ++i) {
        if (queueFamilies[i].queueFlags & vk::QueueFlagBits::eGraphics) {
            mQueueFamilyIndex_ = static_cast<uint32_t>(i);
            mQueueIndex_ = 0;
            break;
        }
    }
    if (mQueueFamilyIndex_ == 0xFFFFFFFF) {
        throw std::runtime_error("Vulkan: no graphics queue family");
    }
    const float queuePriority = 1.0f;
    vk::DeviceQueueCreateInfo queueCI;
    queueCI.queueFamilyIndex = mQueueFamilyIndex_;
    queueCI.queueCount = 1;
    queueCI.pQueuePriorities = &queuePriority;

    const std::vector<vk::ExtensionProperties> availableDeviceExtensions = mPhysicalDevice_.enumerateDeviceExtensionProperties();
    for (const std::string& wanted : getDeviceExtensionsForOpenXR(xrInstance, systemId)) {
        const bool available = std::any_of(availableDeviceExtensions.begin(), availableDeviceExtensions.end(),
            [&](const vk::ExtensionProperties& e) { return wanted == e.extensionName.data(); });
        if (available) mDeviceExtensionNames_.push_back(wanted);
    }
    std::vector<const char*> deviceExtensions;
    for (const std::string& name : mDeviceExtensionNames_) deviceExtensions.push_back(name.c_str());

    const vk::PhysicalDeviceFeatures features = mPhysicalDevice_.getFeatures();

    // Multiview: required, the stereo render pass draws both eyes at once.
    {
        auto supported = mPhysicalDevice_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceMultiviewFeatures>();
        if (!supported.get<vk::PhysicalDeviceMultiviewFeatures>().multiview) {
            throw std::runtime_error("Vulkan multiview is not supported on this device");
        }
    }
    vk::PhysicalDeviceMultiviewFeatures multiviewFeatures{};
    multiviewFeatures.multiview = VK_TRUE;

    vk::DeviceCreateInfo deviceCI;
    deviceCI.pNext = &multiviewFeatures;
    deviceCI.queueCreateInfoCount = 1;
    deviceCI.pQueueCreateInfos = &queueCI;
    deviceCI.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
    deviceCI.ppEnabledExtensionNames = deviceExtensions.data();
    deviceCI.pEnabledFeatures = &features;
    mDevice_ = mPhysicalDevice_.createDevice(deviceCI);

    mGraphicsQueue_ = mDevice_.getQueue(mQueueFamilyIndex_, mQueueIndex_);

    // ---- the frame's command buffer and fence ---------------------------------------------
    vk::CommandPoolCreateInfo cmdPoolCI;
    cmdPoolCI.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    cmdPoolCI.queueFamilyIndex = mQueueFamilyIndex_;
    mCommandPool_ = mDevice_.createCommandPool(cmdPoolCI);

    vk::CommandBufferAllocateInfo allocateInfo;
    allocateInfo.commandPool = mCommandPool_;
    allocateInfo.level = vk::CommandBufferLevel::ePrimary;
    allocateInfo.commandBufferCount = 1;
    cmdBuffer = mDevice_.allocateCommandBuffers(allocateInfo)[0];

    vk::FenceCreateInfo fenceCI{};
    fenceCI.flags = vk::FenceCreateFlagBits::eSignaled;
    fence = mDevice_.createFence(fenceCI);

    // ---- descriptors ----------------------------------------------------------------------
    const uint32_t maxSets = 1024;
    const std::vector<vk::DescriptorPoolSize> poolSizes{
        {vk::DescriptorType::eSampler, 16 * maxSets},
        {vk::DescriptorType::eSampledImage, 16 * maxSets},
        {vk::DescriptorType::eStorageImage, 16 * maxSets},
        {vk::DescriptorType::eUniformBuffer, 16 * maxSets},
        {vk::DescriptorType::eStorageBuffer, 16 * maxSets},
        {vk::DescriptorType::eCombinedImageSampler, 16 * maxSets}
    };
    vk::DescriptorPoolCreateInfo descPoolCI;
    descPoolCI.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    descPoolCI.maxSets = maxSets;
    descPoolCI.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    descPoolCI.pPoolSizes = poolSizes.data();
    mDescriptorPool_ = mDevice_.createDescriptorPool(descPoolCI);

    mWorldLockedCameraUniform_ = std::make_unique<UniformBuffer>(*this, sizeof(StereoCamera), nullptr);
    mHeadLockedCameraUniform_ = std::make_unique<UniformBuffer>(*this, sizeof(StereoCamera), nullptr);
}

void GraphicsContextXR::setupDebugMessenger() {
    VkDebugUtilsMessengerCreateInfoEXT createInfo;
    populateDebugMessengerCreateInfo(createInfo);

    const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(mInstance_, "vkCreateDebugUtilsMessengerEXT"));
    if (create == nullptr || create(mInstance_, &createInfo, nullptr, &mDebugMessenger_) != VK_SUCCESS) {
        LOG_W("Vulkan: failed to set up the debug messenger");
        mDebugMessenger_ = VK_NULL_HANDLE;
    }
}

void GraphicsContextXR::CreateRenderPass(const std::vector<int64_t>& colorFormats, int64_t depthFormat,
                                         uint32_t viewCount) {
    mViewCount_ = viewCount;
    // RenderPass
    std::vector<vk::AttachmentDescription> attachmentDescriptions{};
    std::vector<vk::AttachmentReference> colorAttachmentReferences{};
    vk::AttachmentReference depthAttachmentReference;
    for (const auto &colorFormat : colorFormats) {
        vk::AttachmentDescription desc{};
        desc.flags = {};
        desc.format = static_cast<vk::Format>(colorFormat);
        desc.samples = vk::SampleCountFlagBits::e1;
        // Clear on load: on a tiled GPU this costs nothing, unlike loading the old contents.
        desc.loadOp = vk::AttachmentLoadOp::eClear;
        desc.storeOp = vk::AttachmentStoreOp::eStore;
        desc.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
        desc.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
        // Cleared on load, so the previous contents/layout don't matter.
        desc.initialLayout = vk::ImageLayout::eUndefined;
        desc.finalLayout = vk::ImageLayout::eColorAttachmentOptimal; // what OpenXR expects on release

        attachmentDescriptions.emplace_back(desc);
        colorAttachmentReferences.push_back({
            static_cast<uint32_t>(attachmentDescriptions.size() - 1),
            vk::ImageLayout::eColorAttachmentOptimal
        });
    }

    if (depthFormat) {
        vk::AttachmentDescription depthDesc{};
        depthDesc.flags = {};
        depthDesc.format = static_cast<vk::Format>(depthFormat);
        depthDesc.samples = vk::SampleCountFlagBits::e1;
        depthDesc.loadOp = vk::AttachmentLoadOp::eClear;
        // Depth isn't submitted to the compositor, so it never needs to leave tile memory.
        depthDesc.storeOp = vk::AttachmentStoreOp::eDontCare;
        depthDesc.stencilLoadOp = vk::AttachmentLoadOp::eClear;
        depthDesc.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
        depthDesc.initialLayout = vk::ImageLayout::eUndefined;
        depthDesc.finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

        attachmentDescriptions.emplace_back(depthDesc);
        depthAttachmentReference = {
            static_cast<uint32_t>(attachmentDescriptions.size() - 1),
            vk::ImageLayout::eDepthStencilAttachmentOptimal
        };
    }

    vk::SubpassDescription subpassDescription;
    subpassDescription.flags = {};
    subpassDescription.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpassDescription.inputAttachmentCount = 0;
    subpassDescription.pInputAttachments = nullptr;
    subpassDescription.colorAttachmentCount = static_cast<uint32_t>(colorAttachmentReferences.size());
    subpassDescription.pColorAttachments = colorAttachmentReferences.data();
    subpassDescription.pResolveAttachments = nullptr;
    subpassDescription.pDepthStencilAttachment = depthFormat ? &depthAttachmentReference : nullptr;
    subpassDescription.preserveAttachmentCount = 0;
    subpassDescription.pPreserveAttachments = nullptr;

    vk::SubpassDependency subpassDependency;
    subpassDependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    subpassDependency.dstSubpass = 0;
    subpassDependency.srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                                     vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                     vk::PipelineStageFlagBits::eLateFragmentTests;
    subpassDependency.dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                                     vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                     vk::PipelineStageFlagBits::eLateFragmentTests;
    subpassDependency.srcAccessMask = {};
    subpassDependency.dstAccessMask = vk::AccessFlagBits::eColorAttachmentRead | vk::AccessFlagBits::eColorAttachmentWrite |
                                      vk::AccessFlagBits::eDepthStencilAttachmentRead |
                                      vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    subpassDependency.dependencyFlags = {};

    vk::RenderPassCreateInfo renderPassCI;
    renderPassCI.pNext = nullptr;
    renderPassCI.flags = {};
    renderPassCI.attachmentCount = static_cast<uint32_t>(attachmentDescriptions.size());
    renderPassCI.pAttachments = attachmentDescriptions.data();
    renderPassCI.subpassCount = 1;
    renderPassCI.pSubpasses = &subpassDescription;
    renderPassCI.dependencyCount = 1;
    renderPassCI.pDependencies = &subpassDependency;

    // Multiview: view i renders to array layer i; the views are correlated (stereo), which
    // lets the driver share work between them.
    const uint32_t viewMask = (viewCount >= 32) ? 0xFFFFFFFFu : ((1u << viewCount) - 1u);
    vk::RenderPassMultiviewCreateInfo multiviewCI{};
    multiviewCI.subpassCount = 1;
    multiviewCI.pViewMasks = &viewMask;
    multiviewCI.correlationMaskCount = 1;
    multiviewCI.pCorrelationMasks = &viewMask;
    if (viewCount > 1) {
        renderPassCI.pNext = &multiviewCI;
    }
    mRenderPass_ = mDevice_.createRenderPass(renderPassCI);
}

GraphicsContextXR::~GraphicsContextXR() {
    mDevice_.waitIdle();

    for (auto& [views, framebuffer] : mFramebuffers_) {
        mDevice_.destroy(framebuffer, nullptr);
    }
    mFramebuffers_.clear();

    // Before the device they were allocated from.
    mWorldLockedCameraUniform_.reset();
    mHeadLockedCameraUniform_.reset();

    mDevice_.destroy(mDescriptorPool_, nullptr);

    mDevice_.destroy(fence, nullptr);

    mDevice_.freeCommandBuffers(mCommandPool_, { cmdBuffer });
    mDevice_.destroy(mCommandPool_, nullptr);

    mDevice_.destroy(nullptr);

    if (mDebugMessenger_ != VK_NULL_HANDLE) {
        const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(mInstance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy != nullptr) destroy(mInstance_, mDebugMessenger_, nullptr);
    }
    mInstance_.destroy(nullptr);
}

const XrGraphicsBindingVulkanKHR* GraphicsContextXR::GetGraphicsBinding() {
    mGraphicsBinding_ = {XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    mGraphicsBinding_.instance = mInstance_;
    mGraphicsBinding_.physicalDevice = mPhysicalDevice_;
    mGraphicsBinding_.device = mDevice_;
    mGraphicsBinding_.queueFamilyIndex = mQueueFamilyIndex_;
    mGraphicsBinding_.queueIndex = mQueueIndex_;
    return &mGraphicsBinding_;
}

XrSwapchainImageBaseHeader* GraphicsContextXR::AllocateSwapchainImageData(XrSwapchain swapchain,
                                                                          SwapchainType type,
                                                                          uint32_t count) {
    auto& entry = mSwapchainImages_[swapchain];
    entry.first = type;
    entry.second.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
    return reinterpret_cast<XrSwapchainImageBaseHeader*>(entry.second.data());
}

void GraphicsContextXR::FreeSwapchainImageData(XrSwapchain swapchain) {
    mSwapchainImages_.erase(swapchain);
}

VkImage GraphicsContextXR::GetSwapchainImage(XrSwapchain swapchain, uint32_t index) {
    return mSwapchainImages_.at(swapchain).second.at(index).image;
}

vk::ImageView GraphicsContextXR::CreateImageView(const ImageViewCreateInfo &imageViewCI) {
    vk::ImageViewCreateInfo vkImageViewCI;
    vkImageViewCI.pNext = nullptr;
    vkImageViewCI.flags = {};
    vkImageViewCI.image = imageViewCI.image;
    vkImageViewCI.viewType = vk::ImageViewType(imageViewCI.view);
    vkImageViewCI.format = imageViewCI.format;
    vkImageViewCI.components = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A};
    vkImageViewCI.subresourceRange.aspectMask = imageViewCI.aspect;
    vkImageViewCI.subresourceRange.baseMipLevel = imageViewCI.baseMipLevel;
    vkImageViewCI.subresourceRange.levelCount = imageViewCI.levelCount;
    vkImageViewCI.subresourceRange.baseArrayLayer = imageViewCI.baseArrayLayer;
    vkImageViewCI.subresourceRange.layerCount = imageViewCI.layerCount;
    return mDevice_.createImageView(vkImageViewCI, nullptr);
}

void GraphicsContextXR::DestroyImageView(VkImageView& imageView) {
    destroyFramebuffersUsing(imageView);
    vkDestroyImageView(mDevice_, imageView, nullptr);
    imageView = nullptr;
}

void GraphicsContextXR::destroyFramebuffersUsing(VkImageView imageView) {
    for (auto it = mFramebuffers_.begin(); it != mFramebuffers_.end();) {
        if (it->first.first == imageView || it->first.second == imageView) {
            mDevice_.destroy(it->second, nullptr);
            it = mFramebuffers_.erase(it);
        } else {
            ++it;
        }
    }
}

void GraphicsContextXR::BeginRendering() {
    mDevice_.waitForFences(fence, true, UINT64_MAX);
    mDevice_.resetFences(fence);
    beginFrame(0); // one frame in flight: always slot 0; advances getFrameSerial()

    cmdBuffer.reset();

    vk::CommandBufferBeginInfo beginInfo;
    beginInfo.pNext = nullptr;
    beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    beginInfo.pInheritanceInfo = nullptr;
    cmdBuffer.begin(beginInfo);
}

void GraphicsContextXR::EndRendering() {
    if (inRenderPass) {
        cmdBuffer.endRenderPass();
        inRenderPass = false;
    }

    cmdBuffer.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmdBuffer;
    mGraphicsQueue_.submit(1, &submitInfo, fence);
}

void GraphicsContextXR::BeginMainRenderPass(VkImageView colorView, VkImageView depthStencilView,
                                            uint32_t width, uint32_t height,
                                            const std::array<float, 4>& clearColor, float clearDepth) {
    if (inRenderPass) {
        cmdBuffer.endRenderPass();
        inRenderPass = false;
    }

    // The swapchains hand out the same few image views frame after frame: one framebuffer
    // per pair, kept.
    vk::Framebuffer& framebuffer = mFramebuffers_[{colorView, depthStencilView}];
    if (!framebuffer) {
        std::vector<vk::ImageView> attachments{vk::ImageView(colorView)};
        if (depthStencilView) attachments.push_back(vk::ImageView(depthStencilView));

        vk::FramebufferCreateInfo framebufferCI;
        framebufferCI.renderPass = mRenderPass_;
        framebufferCI.attachmentCount = static_cast<uint32_t>(attachments.size());
        framebufferCI.pAttachments = attachments.data();
        framebufferCI.width = width;
        framebufferCI.height = height;
        framebufferCI.layers = 1; // multiview: the layers come from the pass's view mask
        framebuffer = mDevice_.createFramebuffer(framebufferCI, nullptr);
    }

    // The render pass clears every attachment on load (see CreateRenderPass).
    std::array<vk::ClearValue, 2> clearValues;
    clearValues[0].color = vk::ClearColorValue(clearColor);
    clearValues[1].depthStencil = vk::ClearDepthStencilValue{clearDepth, 0};

    vk::RenderPassBeginInfo renderPassBegin;
    renderPassBegin.renderPass = mRenderPass_;
    renderPassBegin.framebuffer = framebuffer;
    renderPassBegin.renderArea.offset = vk::Offset2D{0, 0};
    renderPassBegin.renderArea.extent = vk::Extent2D{width, height};
    renderPassBegin.clearValueCount = depthStencilView ? 2u : 1u;
    renderPassBegin.pClearValues = clearValues.data();
    cmdBuffer.beginRenderPass(renderPassBegin, vk::SubpassContents::eInline);
    inRenderPass = true;

    const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
    const vk::Rect2D scissor{{0, 0}, {width, height}};
    cmdBuffer.setViewport(0, 1, &viewport);
    cmdBuffer.setScissor(0, 1, &scissor);
}

void GraphicsContextXR::loadXrVulkanFunctions(XrInstance xrInstance) {
    // XR_KHR_vulkan_enable's functions are not exported by the loader: look them up.
    OPENXR_CHECK(
        xrGetInstanceProcAddr(xrInstance, "xrGetVulkanGraphicsRequirementsKHR",
                              (PFN_xrVoidFunction *)&xrGetVulkanGraphicsRequirementsKHR),
        "Failed to get InstanceProcAddr for xrGetVulkanGraphicsRequirementsKHR."
    )
    OPENXR_CHECK(
        xrGetInstanceProcAddr(xrInstance, "xrGetVulkanInstanceExtensionsKHR",
                              (PFN_xrVoidFunction *)&xrGetVulkanInstanceExtensionsKHR),
        "Failed to get InstanceProcAddr for xrGetVulkanInstanceExtensionsKHR."
    )
    OPENXR_CHECK(
        xrGetInstanceProcAddr(xrInstance, "xrGetVulkanDeviceExtensionsKHR",
                              (PFN_xrVoidFunction *)&xrGetVulkanDeviceExtensionsKHR),
        "Failed to get InstanceProcAddr for xrGetVulkanDeviceExtensionsKHR."
    )
    OPENXR_CHECK(
        xrGetInstanceProcAddr(xrInstance, "xrGetVulkanGraphicsDeviceKHR",
                              (PFN_xrVoidFunction *)&xrGetVulkanGraphicsDeviceKHR),
        "Failed to get InstanceProcAddr for xrGetVulkanGraphicsDeviceKHR."
    )
    if (!xrGetVulkanGraphicsRequirementsKHR || !xrGetVulkanInstanceExtensionsKHR ||
        !xrGetVulkanDeviceExtensionsKHR || !xrGetVulkanGraphicsDeviceKHR) {
        throw std::runtime_error("OpenXR: XR_KHR_vulkan_enable functions are not available");
    }
}

std::vector<std::string> GraphicsContextXR::getInstanceExtensionsForOpenXR(XrInstance xrInstance, XrSystemId systemId) {
    uint32_t size = 0;
    OPENXR_CHECK(
        xrGetVulkanInstanceExtensionsKHR(xrInstance, systemId, 0, &size, nullptr),
        "Failed to get Vulkan Instance Extensions."
    )
    std::vector<char> names(size + 1, '\0');
    OPENXR_CHECK(
        xrGetVulkanInstanceExtensionsKHR(xrInstance, systemId, size, &size, names.data()),
        "Failed to get Vulkan Instance Extensions."
    )
    return splitBySpace(names);
}

std::vector<std::string> GraphicsContextXR::getDeviceExtensionsForOpenXR(XrInstance xrInstance, XrSystemId systemId) {
    uint32_t size = 0;
    OPENXR_CHECK(
        xrGetVulkanDeviceExtensionsKHR(xrInstance, systemId, 0, &size, nullptr),
        "Failed to get Vulkan Device Extensions."
    )
    std::vector<char> names(size + 1, '\0');
    OPENXR_CHECK(
        xrGetVulkanDeviceExtensionsKHR(xrInstance, systemId, size, &size, names.data()),
        "Failed to get Vulkan Device Extensions."
    )
    return splitBySpace(names);
}

} // namespace clay

#endif //CLAY_PLATFORM_XR
