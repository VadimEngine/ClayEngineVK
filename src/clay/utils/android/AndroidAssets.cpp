#ifdef CLAY_OS_ANDROID
// class
#include "clay/utils/android/AndroidAssets.h"
// standard lib
#include <memory>
#include <stdexcept>
// third party
#include <android/bitmap.h>
#include <android/imagedecoder.h>

namespace clay::android {

namespace {

// Closed on every way out (the errors below throw).
using AssetPtr = std::unique_ptr<AAsset, void (*)(AAsset*)>;

AssetPtr openAsset(AAssetManager* assets, const std::string& path, int mode) {
    AssetPtr asset(AAssetManager_open(assets, path.c_str(), mode), &AAsset_close);
    if (!asset) throw std::runtime_error("Failed to open asset: " + path);
    return asset;
}

} // namespace

utils::FileData loadAssetFile(AAssetManager* assets, const std::filesystem::path& path) {
    const std::string name = path.generic_string();
    const AssetPtr asset = openAsset(assets, name, AASSET_MODE_BUFFER);
    const size_t fileSize = static_cast<size_t>(AAsset_getLength(asset.get()));

    // AAsset_read may return less than asked (large compressed assets come in pieces), so
    // read until the whole file is in.
    auto buffer = std::make_unique<unsigned char[]>(fileSize);
    size_t got = 0;
    while (got < fileSize) {
        const int n = AAsset_read(asset.get(), buffer.get() + got, fileSize - got);
        if (n <= 0) break;
        got += static_cast<size_t>(n);
    }
    if (got != fileSize) throw std::runtime_error("Short read of asset: " + name);

    return {std::move(buffer), fileSize};
}

utils::ImageData loadAssetImage(AAssetManager* assets, const std::filesystem::path& path) {
    const std::string name = path.generic_string();
    const AssetPtr asset = openAsset(assets, name, AASSET_MODE_STREAMING);

    AImageDecoder* rawDecoder = nullptr;
    if (AImageDecoder_createFromAAsset(asset.get(), &rawDecoder) != ANDROID_IMAGE_DECODER_SUCCESS) {
        throw std::runtime_error("Failed to create image decoder for asset: " + name);
    }
    const std::unique_ptr<AImageDecoder, void (*)(AImageDecoder*)> decoder(rawDecoder, &AImageDecoder_delete);
    // Always RGBA8, whatever the file holds (greyscale, RGB565, ...).
    AImageDecoder_setAndroidBitmapFormat(decoder.get(), ANDROID_BITMAP_FORMAT_RGBA_8888);

    const AImageDecoderHeaderInfo* info = AImageDecoder_getHeaderInfo(decoder.get());
    utils::ImageData image{};
    image.width = AImageDecoderHeaderInfo_getWidth(info);
    image.height = AImageDecoderHeaderInfo_getHeight(info);
    image.channels = 4;

    const size_t stride = static_cast<size_t>(image.width) * 4;
    const size_t size = stride * static_cast<size_t>(image.height);
    image.pixels = std::make_unique<unsigned char[]>(size);
    if (AImageDecoder_decodeImage(decoder.get(), image.pixels.get(), stride, size) != ANDROID_IMAGE_DECODER_SUCCESS) {
        throw std::runtime_error("Failed to decode image asset: " + name);
    }
    return image;
}

std::vector<std::string> listAssetDir(AAssetManager* assets, const std::string& dir) {
    std::vector<std::string> files;
    if (AAssetDir* assetDir = AAssetManager_openDir(assets, dir.c_str())) {
        while (const char* name = AAssetDir_getNextFileName(assetDir)) files.push_back(dir + "/" + name);
        AAssetDir_close(assetDir);
    }
    return files;
}

} // namespace clay::android

#endif // CLAY_OS_ANDROID
