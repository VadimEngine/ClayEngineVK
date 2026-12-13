#pragma once
// standard lib
#include <cstring> // memcpy
// third party
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan.h>
#include "clay/utils/common/Utils.h"

namespace clay {

class BaseGraphicsContext {
public:

    virtual ~BaseGraphicsContext();

    void createBuffer(
        vk::DeviceSize size,
        vk::BufferUsageFlags usage,
        vk::MemoryPropertyFlags properties,
        vk::Buffer& buffer,
        vk::DeviceMemory& bufferMemory
    );

    void copyBuffer(vk::Buffer srcBuffer, vk::Buffer dstBuffer, vk::DeviceSize size);

    void createImage(
        uint32_t width,
        uint32_t height,
        uint32_t mipLevels,
        vk::SampleCountFlagBits numSamples,
        vk::Format format,
        vk::ImageTiling tiling,
        vk::ImageUsageFlags usage,
        vk::MemoryPropertyFlags properties,
        vk::Image& image,
        vk::DeviceMemory& imageMemory
    );

    // Uploads pixels into mip 0 of an image through a staging buffer; the image is left in
    // eTransferDstOptimal (generate mips or transition it to be sampled next).
    void populateImage(vk::Image image, utils::ImageData& imageData);

    // The same for raw tightly-packed pixels of any format (e.g. one byte per pixel for
    // vk::Format::eR8Unorm glyph bitmaps). `format` is the image's format.
    void populateImage(vk::Image image, const void* pixels, vk::DeviceSize byteSize,
                       uint32_t width, uint32_t height, vk::Format format = vk::Format::eR8G8B8A8Unorm);

    vk::ImageView createImageView(vk::Image image, vk::Format format, vk::ImageAspectFlags aspectFlags, uint32_t mipLevels);

    void transitionImageLayout(vk::Image image, vk::Format format, vk::ImageLayout oldLayout, vk::ImageLayout newLayout, uint32_t mipLevels);

    void copyBufferToImage(vk::Buffer buffer, vk::Image image, uint32_t width, uint32_t height);

    uint32_t findMemoryType(uint32_t typeFilter, vk::MemoryPropertyFlags properties);

    vk::CommandBuffer beginSingleTimeCommands();

    void endSingleTimeCommands(vk::CommandBuffer commandBuffer);

    vk::Device getDevice() const;

    vk::Instance getInstance() const;

    std::pair<int, int> getFrameDimensions() const;

    // Frame bookkeeping for per-frame transient GPU data (e.g. instance buffers). The
    // platform app calls beginFrame() once per rendered frame, after waiting on that
    // frame slot's fence — so anything the slot's previous frame used is free again.
    // A serial of 0 means the platform does not track frames (such data is then unused).
    void beginFrame(uint32_t frameSlot) { mFrameSlot_ = frameSlot; ++mFrameSerial_; }
    uint64_t getFrameSerial() const { return mFrameSerial_; }
    uint32_t getFrameSlot() const { return mFrameSlot_; }

protected:
    uint64_t mFrameSerial_ = 0;
    uint32_t mFrameSlot_ = 0;
    // initializer list instead
    vk::Device mDevice_ = nullptr;
    vk::Instance mInstance_ = nullptr;

    std::pair<int, int> mFrameDimensions_;
public:
    vk::PhysicalDevice mPhysicalDevice_ = nullptr;
    vk::RenderPass mRenderPass_ = nullptr;
    vk::DescriptorPool mDescriptorPool_ = nullptr;
    vk::CommandPool mCommandPool_ = nullptr;
    vk::Queue mGraphicsQueue_ = nullptr;
};

} // namespace clay