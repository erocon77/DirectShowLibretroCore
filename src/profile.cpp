// SPDX-License-Identifier: GPL-3.0-or-later
#include "profile.hpp"
#include <windows.h>
#include <objbase.h>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace capture {
namespace {
constexpr char viewport_header[] = "DSCAP-CROP 1\n";
constexpr size_t max_key_size = 128 * 1024;

std::filesystem::path viewport_path(const CropProfile& profile, const std::string& key) {
    return profile.directory / ("viewport-" + stable_id(key) + ".txt");
}
}

bool valid_profile(const std::filesystem::path& path) {
    if (CompareStringOrdinal(path.extension().c_str(), -1, L".dscap", -1, TRUE) != CSTR_EQUAL)
        return false;
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || error) return false;
    char buffer[32]{};
    std::ifstream file(path, std::ios::binary);
    file.read(buffer, sizeof(buffer));
    if (!file.eof() || file.bad()) return false;
    std::string_view text(buffer, size_t(file.gcount()));
    if (text.substr(0, 3) == "\xef\xbb\xbf") text.remove_prefix(3);
    return text == "DSCAP 1" || text == "DSCAP 1\n" || text == "DSCAP 1\r\n";
}

std::string crop_profile_key(const CropProfile& profile, const Result& result,
                             const Processing& processing, const CropGeometry& geometry) {
    const auto& catalog = result.catalog;
    const auto& video = result.video;
    // Keep the key of saved 240p viewports when the old combined mode is
    // translated into YADIF, Half Height, and crop after scaling.
    const bool legacy_yadif = processing.method == "yadif2x" && processing.scan != "extract" &&
        geometry.scan != 0 && processing.scale.before_crop && !processing.scale.width &&
        processing.scale.height == -1;
    std::ostringstream key;
    key.imbue(std::locale::classic());
    key << std::quoted(profile.content_path) << ' '
        << std::quoted(catalog.selected_video) << ' ' << std::quoted(catalog.selected_input) << ' '
        << std::quoted(catalog.selected_standard) << ' ' << std::quoted(catalog.selected_video_format) << ' '
        << video.width << ' ' << video.height << ' ' << video.pitch << ' ' << int(video.pixel) << ' '
        << std::setprecision(std::numeric_limits<double>::max_digits10) << video.fps << ' '
        << video.bottom_up << ' ' << video.interlaced << ' ' << video.one_field << ' ' << video.first_parity << ' '
        << std::quoted(processing.scan) << ' '
        << std::quoted(legacy_yadif ? "yadif2x_downscale" : processing.method) << ' '
        << std::quoted(processing.order) << ' '
        << int(legacy_yadif ? processing.scale.filter : DownscaleFilter::Box) << ' '
        << geometry.width << ' ' << geometry.height << ' ' << geometry.scan << ' ' << geometry.parity;
    if (processing.scale.before_crop && !legacy_yadif && (processing.scale.width || processing.scale.height))
        key << " scale " << processing.scale.width << ' ' << processing.scale.height << ' '
            << int(processing.scale.fit) << ' ' << int(processing.scale.filter);
    return key.str();
}

CropResult save_viewport(const CropProfile& profile, const std::string& key,
                         const CropViewport& viewport, const CropGeometry& geometry) {
    if (profile.directory.empty() || key.empty() || key.size() > max_key_size)
        return CropResult::StorageUnavailable;
    if (!viewport.valid(geometry)) return CropResult::InvalidSavedViewport;
    std::error_code error;
    std::filesystem::create_directories(profile.directory, error);
    GUID guid{};
    wchar_t name[40]{};
    if (error || FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, name, int(std::size(name))))
        return CropResult::StorageUnavailable;
    const auto path = viewport_path(profile, key);
    const auto temporary = profile.directory / (std::wstring(name) + L".tmp");
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.imbue(std::locale::classic());
    file << viewport_header << key << '\n' << viewport.left << ' ' << viewport.top << ' '
         << viewport.right << ' ' << viewport.bottom << '\n';
    file.close();
    if (file && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return CropResult::Saved;
    std::filesystem::remove(temporary, error);
    return CropResult::StorageUnavailable;
}

CropResult load_viewport(const CropProfile& profile, const std::string& key,
                         CropViewport& viewport, const CropGeometry& geometry) {
    if (profile.directory.empty() || key.empty() || key.size() > max_key_size)
        return CropResult::StorageUnavailable;
    std::error_code error;
    const auto path = viewport_path(profile, key);
    const auto size = std::filesystem::file_size(path, error);
    if (error == std::errc::no_such_file_or_directory) return CropResult::NoSavedViewport;
    if (error) return CropResult::StorageUnavailable;
    const auto prefix = std::string(viewport_header) + key + '\n';
    if (size < prefix.size() || size > prefix.size() + 64) return CropResult::InvalidSavedViewport;
    std::ifstream file(path, std::ios::binary);
    if (!file) return CropResult::StorageUnavailable;
    std::string record(size_t(size), '\0');
    if (!file.read(record.data(), std::streamsize(record.size())) || file.peek() != EOF ||
        record.compare(0, prefix.size(), prefix) != 0) return CropResult::InvalidSavedViewport;
    std::istringstream edges(record.substr(prefix.size()));
    edges.imbue(std::locale::classic());
    CropViewport loaded;
    if (!(edges >> loaded.left >> loaded.top >> loaded.right >> loaded.bottom) ||
        !(edges >> std::ws).eof() || !loaded.valid(geometry)) return CropResult::InvalidSavedViewport;
    viewport = loaded;
    return CropResult::Restored;
}
} // namespace capture
