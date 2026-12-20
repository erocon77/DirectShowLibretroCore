// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "capture.hpp"
#include <chrono>
#include <functional>
#include <memory>
#include <vector>

namespace capture {
using Clock = std::chrono::steady_clock;
struct Frame {
    unsigned width{}, height{};
    std::vector<uint32_t> pixels;
    Clock::time_point received;
    Clock::time_point due;
    int64_t pts{-1};
};
enum class CropAction { None, Detect, Clear, Reset };
enum class CropResult { None, Detected, NoBorders, Cleared, Reset };
enum class DownscaleFilter { Even, Odd, Box, Bicubic, Lanczos2, Spline36 };
constexpr int crop_limit = 300;
struct Crop {
    int top{}, left{}, right{}, bottom{};
    CropAction action{};
    uint64_t revision{};
};
struct Processing {
    std::string scan, method, order;
    int matrix{}, range{};
    bool reduce_flicker{true};
    Crop crop;
    DownscaleFilter downscale_filter{DownscaleFilter::Box};
    bool downscale_reduce_flicker{};
    bool extraction_edge_lock{};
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

class Processor {
public:
    Processor();
    ~Processor();
    Processor(const Processor&) = delete;
    Processor& operator=(const Processor&) = delete;
    void reset(bool reset_viewport = false);
    void configure_crop(const Crop& options, Clock::time_point now);
    CropResult take_crop_result(Clock::time_point now);
    std::vector<std::shared_ptr<Frame>> video(const VideoFormat& format, const Sample& sample,
        const Processing& options, Clock::time_point received, bool& single_field, bool& half_height,
        const std::function<void(const std::shared_ptr<Frame>&)>& first_ready = {});
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::vector<int16_t> audio_pcm(const AudioFormat& format, const Sample& sample);
} // namespace capture
