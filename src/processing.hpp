#pragma once

#include "capture.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

namespace capture {
struct Frame {
    unsigned width{}, height{};
    unsigned before_scale_width{}, before_scale_height{};
    std::vector<uint32_t> pixels;
    Clock::time_point received;
    Clock::time_point due;
    int64_t pts{-1};
};
enum class CropAction { None, Detect, Clear, Reset, Save, Restore };
enum class CropResult { None, Detected, NoBorders, Cleared, Reset, Saved, Restored,
    NoCapture, NoViewport, NoSavedViewport, InvalidSavedViewport, StorageUnavailable };
enum class DownscaleFilter { Even, Odd, Box, Bicubic, Lanczos2, Spline36 };
enum class FlickerReduction { Default, Off, Adaptive, EdgeLock };
enum class ScaleFit { Stretch, Pad, Crop };
struct Scale {
    // 0 = native, -1 = half, positive = maximum output dimension.
    int width{}, height{};
    ScaleFit fit{};
    DownscaleFilter filter{DownscaleFilter::Box};
    bool before_crop{};
    bool operator==(const Scale& other) const {
        return std::tie(width, height, fit, filter, before_crop) ==
               std::tie(other.width, other.height, other.fit, other.filter, other.before_crop);
    }
};
struct ColorCorrection {
    int chroma_half_px{}, black{}, white{255}, saturation{100}, hue{};
    bool operator==(const ColorCorrection& other) const {
        return std::tie(chroma_half_px, black, white, saturation, hue) ==
               std::tie(other.chroma_half_px, other.black, other.white, other.saturation, other.hue);
    }
};
constexpr int crop_limit = 300;
struct Crop {
    int top{}, left{}, right{}, bottom{};
    CropAction action{};
    uint64_t revision{};
};
struct CropGeometry {
    unsigned width{}, height{};
    // 0 = progressive, 1 = paired fields, 2 = single field.
    int scan{}, parity{-1};
    bool operator==(const CropGeometry& other) const {
        return width == other.width && height == other.height && scan == other.scan && parity == other.parity;
    }
};
struct CropViewport {
    int left{}, top{}, right{}, bottom{};
    bool valid(const CropGeometry& geometry) const;
};
struct Processing {
    std::string scan, method, order;
    int matrix{}, range{};
    FlickerReduction flicker{FlickerReduction::Default};
    Crop crop;
    Scale scale;
    ColorCorrection color;
};
struct OutputInfo {
    unsigned width{}, height{};
    double fps{}, sample_rate{};
    float dar{};
    bool audio_enabled{};
    unsigned max_width{}, max_height{};
};
OutputInfo output_info(const VideoFormat& video, const AudioFormat& audio,
                       const Processing& options, const std::string& dar,
                       bool analog, bool audio_enabled, bool single_field, bool half_height);
void apply_output_size(OutputInfo& info, const std::string& dar, unsigned width, unsigned height);
void apply_scale_size(OutputInfo& info, const Processing& options, const std::string& dar);

class Processor {
public:
    Processor();
    ~Processor();
    Processor(const Processor&) = delete;
    Processor& operator=(const Processor&) = delete;
    void reset(bool reset_viewport = false);
    void configure_crop(const Crop& options, Clock::time_point now);
    CropResult take_crop_result(Clock::time_point now);
    CropGeometry crop_geometry() const;
    std::optional<CropViewport> locked_crop() const;
    bool restore_crop(const CropViewport& viewport);
    std::vector<std::shared_ptr<Frame>> video(const VideoFormat& format, const Sample& sample,
        const Processing& options, Clock::time_point received, bool& single_field, bool& half_height,
        const std::function<void(const std::shared_ptr<Frame>&)>& first_ready = {});
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::vector<int16_t> audio_pcm(const AudioFormat& format, const Sample& sample);
} // namespace capture
