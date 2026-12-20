// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "processing.hpp"
#include <filesystem>

namespace capture {
bool valid_profile(const std::filesystem::path& path);

struct CropProfile {
    std::filesystem::path directory;
    std::string content_path;
};
std::string crop_profile_key(const CropProfile& profile, const Result& result,
                             const Processing& processing, const CropGeometry& geometry);
CropResult save_viewport(const CropProfile& profile, const std::string& key,
                         const CropViewport& viewport, const CropGeometry& geometry);
CropResult load_viewport(const CropProfile& profile, const std::string& key,
                         CropViewport& viewport, const CropGeometry& geometry);
} // namespace capture
