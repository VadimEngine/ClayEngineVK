#pragma once
#ifdef CLAY_OS_ANDROID
// standard lib
#include <filesystem>
#include <string>
#include <vector>
// third party
#include <android/asset_manager.h>
// clay
#include "clay/utils/common/Utils.h"

// Reading the APK's assets. Shared by everything that runs on Android: the plain Android app
// (AppAndroid, UiComponentAndroid) and the OpenXR app (AppXR, UiComponentXR).
namespace clay::android {

// A whole asset file. Throws std::runtime_error if it is missing or cannot be read in full.
utils::FileData loadAssetFile(AAssetManager* assets, const std::filesystem::path& path);

// An asset image (PNG, JPEG, WebP, ...) decoded to tightly packed RGBA8, whatever its own
// format. Throws std::runtime_error if it is missing or cannot be decoded.
utils::ImageData loadAssetImage(AAssetManager* assets, const std::filesystem::path& path);

// The files directly inside an asset folder, as "<dir>/<name>" (empty if there is none).
std::vector<std::string> listAssetDir(AAssetManager* assets, const std::string& dir);

} // namespace clay::android

#endif // CLAY_OS_ANDROID
