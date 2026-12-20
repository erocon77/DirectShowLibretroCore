// SPDX-License-Identifier: GPL-3.0-or-later AND ISC

#include "processing.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace {
void check(bool result, const char* expectation) {
    if (!result) {
        std::cerr << "FAIL: " << expectation << '\n';
        std::exit(1);
    }
}

capture::Sample grayscale(unsigned width, unsigned height, uint8_t level) {
    capture::Sample sample;
    sample.start = 100000;
    sample.data.assign(size_t(width) * height * 4, level);
    return sample;
}

void crop_checks() {
    using namespace capture;
    const auto now = Clock::now();
    Processor processor;
    bool single{}, half{};
    VideoFormat format;
    format.width = 640;
    format.height = 480;
    format.pitch = format.width * 4;
    format.pixel = Pixel::Bgr32;
    format.fps = 30;
    auto bright = grayscale(format.width, format.height, 80);
    Processing processing{"progressive","bob","tff"};
    processing.crop = {-300, -300};
    auto frame = processor.video(format, bright, processing, now, single, half).front();
    const auto at = [](const Frame& image, unsigned x, unsigned y) {
        return image.pixels[size_t(y) * image.width + x];
    };
    check(frame->width == 940 && frame->height == 780 && frame->pts == bright.start &&
          at(*frame, 299, 300) == 0 && at(*frame, 300, 299) == 0 && at(*frame, 300, 300) == 0x505050,
          "negative top and left expand the frame and pad at the sample boundary");
    processing.crop = {300, 300, -300, -300};
    frame = processor.video(format, bright, processing, now, single, half).front();
    check(frame->width == 640 && frame->height == 480 && at(*frame, 339, 179) == 0x505050 &&
          at(*frame, 340, 179) == 0 && at(*frame, 339, 180) == 0,
          "positive top and left plus negative right and bottom shift and pad at a fixed size");
    processing.crop = {-300, -300, -300, -300};
    frame = processor.video(format, bright, processing, now, single, half).front();
    const auto expanded = output_info(format, {}, processing, "auto", false, false, false, false);
    check(frame->width == 1240 && frame->height == 1080 &&
          expanded.max_width == frame->width && expanded.max_height == frame->height &&
          at(*frame, 939, 779) == 0x505050 && at(*frame, 940, 779) == 0 && at(*frame, 939, 780) == 0,
          "all four edges expand to the advertised maximum output geometry");
    format.width = 64;
    format.height = 48;
    format.pitch = 256;
    auto bordered = grayscale(64, 48, 12);
    for (int y = 5; y < 43; ++y)
        std::fill_n(bordered.data.begin() + (y * 64 + 7) * 4, 50 * 4, uint8_t(128));
    processing.crop = {300, 300, 300, 300};
    frame = processor.video(format, bordered, processing, now, single, half).front();
    check(frame->width == 1 && frame->height == 1 && frame->pixels.front() == 0x0c0c0c,
          "opposing trims retain a valid viewport if their bounds would cross");
    processing.crop = {0, 0, 0, 0, CropAction::Detect, 1};
    processor.configure_crop(processing.crop, now);
    for (int i = 0; i < 20; ++i)
        frame = processor.video(format, grayscale(64, 48, 16), processing, now, single, half).front();
    check(frame->width == 64 && frame->height == 48, "all-dark frames do not set an auto crop");
    const auto later = now + std::chrono::seconds(4);
    for (int i = 0; i < 20; ++i)
        frame = processor.video(format, bordered, processing, later, single, half).front();
    check(frame->width == 64 && processor.take_crop_result(later) == CropResult::NoBorders,
          "one-shot auto crop times out and does not run when content appears later");
    ++processing.crop.revision;
    processor.configure_crop(processing.crop, later);
    for (int i = 0; i < 15; ++i)
        frame = processor.video(format, bordered, processing, later, single, half).front();
    check(frame->width == 64 && frame->height == 48, "auto crop waits for 16 samples");
    frame = processor.video(format, bordered, processing, later, single, half).front();
    check(frame->width == 50 && frame->height == 38 && frame->pixels.front() == 0x808080 &&
          processor.take_crop_result(later) == CropResult::Detected,
          "auto crop detects four stable edges and keeps the interior");
    processing.crop.left = -3;
    processing.crop.top = -1;
    frame = processor.video(format, bordered, processing, now, single, half).front();
    check(frame->width == 53 && frame->height == 39 && at(*frame, 2, 1) == 0x0c0c0c &&
          at(*frame, 3, 1) == 0x808080, "negative correction reveals captured pixels outside the auto viewport");
    frame = processor.video(format, grayscale(64, 48, 128), processing, now, single, half).front();
    check(frame->width == 53 && frame->height == 39, "auto geometry holds across scene changes");
    ++processing.crop.revision;
    processor.configure_crop(processing.crop, later);
    frame = processor.video(format, bordered, processing, later, single, half).front();
    check(frame->width == 53 && frame->height == 39, "rescan keeps the last successful geometry");
    processor.reset();
    check(processor.video(format, bordered, processing, later, single, half).front()->width == 53,
          "a discontinuity preserves the last successful viewport");
    processing.crop = {0, 0, 0, 0, CropAction::Clear, processing.crop.revision + 1};
    processor.configure_crop(processing.crop, later);
    frame = processor.video(format, bordered, processing, later, single, half).front();
    check(frame->width == 64 && frame->height == 48 && processor.take_crop_result(later) == CropResult::Cleared,
          "clear restores full geometry");
    processing.crop = {0, 0, 0, 0, CropAction::Detect, processing.crop.revision + 1};
    processor.configure_crop(processing.crop, later);
    check(processor.take_crop_result(later + std::chrono::seconds(4)) == CropResult::NoBorders,
          "one-shot auto crop expires even if capture provides no frames");
    ++processing.crop.revision;
    const auto reset_time = later + std::chrono::seconds(5);
    processor.configure_crop(processing.crop, reset_time);
    for (int i = 0; i < 16; ++i)
        frame = processor.video(format, bordered, processing, reset_time, single, half).front();
    check(frame->width == 50, "auto crop has a viewport to reset");
    processing.crop = {0, 0, 0, 0, CropAction::Reset, processing.crop.revision + 1};
    processor.configure_crop(processing.crop, reset_time);
    frame = processor.video(format, bordered, processing, reset_time, single, half).front();
    check(frame->width == 64 && frame->height == 48 && frame->pixels.front() == 0x0c0c0c &&
          processor.take_crop_result(reset_time) == CropResult::Reset,
          "reset crop restores the full frame at origin 0,0");

    auto info = output_info(format, {}, processing, "auto", true, false, false, false);
    apply_output_size(info, "auto", 50, 38);
    check(info.dar > 1.31f && info.dar < 1.32f && info.fps == 30, "auto DAR preserves PAR");
    info = output_info(format, {}, processing, "4_3", true, false, false, false);
    apply_output_size(info, "4_3", 50, 38);
    check(info.dar == 4.0f / 3, "manual DAR survives auto crop");

    processing = {"extract","bob","tff"};
    processing.reduce_flicker = false;
    processing.crop = {1, 0, 0, -1};
    for (int y = 0; y < 48; ++y)
        std::fill_n(bordered.data.begin() + y * 256, 256, uint8_t(y + 32));
    auto fields = processor.video(format, bordered, processing, now, single, half);
    check(fields.size() == 2 && fields[0]->height == 24 && fields[0]->pixels[0] == 0x222222 &&
          fields[1]->pixels[0] == 0x232323 && fields[0]->pixels.back() == 0,
          "odd Y offsets are applied in extracted output rows after field selection");
}

void yadif_checks() {
    using namespace capture;
    VideoFormat format;
    format.width = 16;
    format.height = 8;
    format.pitch = 64;
    format.pixel = Pixel::Bgr32;
    format.fps = 30000.0 / 1001;
    auto still = grayscale(16, 8, 60);
    std::fill_n(still.data.begin() + 3 * 64, 64, uint8_t(100));
    Processor processor;
    bool single{}, half{};
    Processing settings{"interlaced","yadif2x","tff"};
    const auto now = Clock::now();
    auto frames = processor.video(format, still, settings, now, single, half);
    check(frames.size() == 2 && frames[0]->pixels[3 * 16] == 0x3c3c3c &&
          frames[1]->pixels[3 * 16] == 0x646464, "YADIF warms up using Bob");
    still.start += 333667;
    frames = processor.video(format, still, settings, now, single, half);
    check(frames[0]->pixels == frames[1]->pixels && frames[0]->pixels[3 * 16] == 0x646464 &&
          frames[0]->pixels[3 * 16 + 8] == 0x646464 && frames[0]->pixels.back() == 0x3c3c3c,
          "YADIF restores stationary fine detail and clamps image edges");
    check(frames[0]->pts == still.start && frames[1]->pts - frames[0]->pts == 166833 &&
          frames[0]->due < frames[1]->due &&
          output_info(format, {}, settings, "auto", true, false, single, half).fps == format.fps * 2,
          "YADIF paired timestamps and NTSC field rate");

    settings.order = "bff";
    processor.reset();
    auto moving = still;
    std::fill_n(moving.data.begin() + 2 * 64, 64, uint8_t(220));
    std::fill_n(moving.data.begin() + 3 * 64, 64, uint8_t(24));
    processor.video(format, still, settings, now, single, half);
    frames = processor.video(format, moving, settings, now, single, half);
    check(frames[0]->pixels[3 * 16] == 0x181818 && frames[1]->pixels[2 * 16] == 0xdcdcdc,
          "BFF YADIF preserves the current native lines in chronological order");
    moving.discontinuity = true;
    frames = processor.video(format, moving, settings, now, single, half);
    check(frames[1]->pixels[3 * 16] == 0x8c8c8c, "discontinuity clears temporal history");

    processor.reset();
    format.fps *= 2;
    format.one_field = true;
    auto field = grayscale(16, 4, 80);
    for (int i = 0; i < 6; ++i) {
        field.parity = i % 2;
        frames = processor.video(format, field, settings, now, single, half);
        check(frames.size() == 1 && frames[0]->height == 8 && frames[0]->pixels[0] == 0x505050,
              "single-field YADIF emits one frame per received sample");
    }
    check(output_info(format, {}, settings, "auto", true, false, single, half).fps == format.fps,
          "single-field YADIF does not double the reported rate");
}

void extraction_edge_lock_checks() {
    using namespace capture;
    VideoFormat format;
    format.width = 11;
    format.height = 14;
    format.pitch = format.width * 4;
    format.pixel = Pixel::Bgr32;
    format.fps = 30000.0 / 1001;
    const auto now = Clock::now();
    bool single{}, half{};
    for (const int parity : {0, 1}) {
        Processor legacy, locked;
        Processing adaptive{"extract", "bob", parity ? "bff" : "tff"};
        Processing edge_lock = adaptive;
        edge_lock.extraction_edge_lock = true;
        const int preferred_row = 3;
        const int other_row = preferred_row + (parity ? -1 : 1);
        const uint8_t stroke = parity ? 10 : 235;
        const auto fixture = [&](uint8_t background) {
            auto sample = grayscale(format.width, format.height, background);
            const auto draw = [&](int y, int phase) {
                std::fill_n(sample.data.begin() + (size_t(2 * y + phase) * format.width + 3) * 4, 4 * 4, stroke);
            };
            draw(preferred_row, parity);
            draw(other_row, 1 - parity);
            return sample;
        };
        const auto old = fixture(60);
        const auto next = fixture(140);
        const auto first = locked.video(format, old, edge_lock, now, single, half);
        const auto old_legacy = legacy.video(format, old, adaptive, now, single, half);
        check(first[1]->pixels == old_legacy[1]->pixels, "edge lock warms up without delaying fields");
        const auto baseline = legacy.video(format, next, adaptive, now, single, half);
        const auto actual = locked.video(format, next, edge_lock, now, single, half);
        const auto at = [&](const Frame& frame, int x, int y) { return frame.pixels[size_t(y) * format.width + x]; };
        const auto pixel = uint32_t(stroke) * 0x010101;
        check(actual.size() == 2 && actual[0]->height == format.height / 2 &&
              actual[0]->pixels == baseline[0]->pixels && actual[1]->pts == baseline[1]->pts &&
              actual[1]->due == baseline[1]->due, "edge lock preserves geometry, preferred field and field timing");
        check(at(*baseline[1], 4, other_row) == pixel && at(*actual[1], 4, preferred_row) == pixel &&
              at(*actual[1], 4, other_row) == 0x8c8c8c,
              "edge lock restores the stroke and clears its displaced copy for either field order");

        auto moving = next;
        for (unsigned x = 0; x < format.width; ++x) {
            const size_t far = (size_t(12 + (1 - parity)) * format.width + x) * 4;
            std::fill_n(moving.data.begin() + far, 4, uint8_t(220));
        }
        const auto motion = locked.video(format, moving, edge_lock, now, single, half);
        check(at(*motion[1], 4, 6) == 0xdcdcdc, "edge lock leaves distant moving pixels in the current field");
        moving.discontinuity = true;
        const auto reset = locked.video(format, moving, edge_lock, now, single, half);
        check(at(*reset[1], 4, other_row) == pixel, "edge lock clears its temporal inputs on a discontinuity");
    }
}

void downscale_checks() {
    using namespace capture;
    VideoFormat format;
    format.width = 17;
    format.height = 24;
    format.pitch = format.width * 4;
    format.pixel = Pixel::Bgr32;
    format.fps = 30000.0 / 1001;
    const auto now = Clock::now();
    bool single{}, half{};
    const struct {
        DownscaleFilter filter;
        std::vector<int> coefficients;
    } cases[] = {
        {DownscaleFilter::Even, {4096, 0}},
        {DownscaleFilter::Odd, {0, 4096}},
        {DownscaleFilter::Box, {2048, 2048}},
        {DownscaleFilter::Bicubic, {-48, -144, 464, 1776, 1776, 464, -144, -48}},
        {DownscaleFilter::Lanczos2, {-36, -172, 477, 1779, 1779, 477, -172, -36}},
        {DownscaleFilter::Spline36, {22, 39, -130, -234, 550, 1801, 1801, 550, -234, -130, 39, 22}},
    };
    for (const auto* order : {"tff", "bff"}) {
        for (const auto& [filter, coefficients] : cases) {
            Processor full, scaled;
            Processing original{"interlaced", "yadif2x", order};
            Processing settings{"interlaced", "yadif2x_downscale", order};
            settings.downscale_filter = filter;
            for (int sample_index = 0; sample_index < 4; ++sample_index) {
                auto sample = grayscale(format.width, format.height, 0);
                sample.start += 333667 * sample_index;
                for (size_t i = 0; i < sample.data.size(); ++i)
                    sample.data[i] = uint8_t(i * 17 + i / format.pitch * 43 + sample_index * 61);
                const auto reference = full.video(format, sample, original, now, single, half);
                std::shared_ptr<Frame> first;
                const auto actual = scaled.video(format, sample, settings, now, single, half,
                    [&](const std::shared_ptr<Frame>& frame) { first = frame; });
                check(actual.size() == 2 && first == actual.front(),
                      "downscale publishes both fields from the current sample with the early first field");
                for (size_t field = 0; field < actual.size(); ++field) {
                    const auto& output = *actual[field];
                    const auto& progressive = *reference[field];
                    check(output.width == format.width && output.height == format.height / 2 &&
                          output.pts == progressive.pts && output.due == progressive.due &&
                          output.received == progressive.received, "downscale keeps width and YADIF timing");
                    for (int y = 0; y < int(output.height); ++y) {
                        for (unsigned x = 0; x < output.width; ++x) {
                            uint32_t expected{};
                            for (unsigned shift : {0u, 8u, 16u}) {
                                int sum = 0;
                                for (int tap = 0; tap < int(coefficients.size()); ++tap) {
                                    const int source_y = std::clamp(2 * y + tap + 1 - int(coefficients.size()) / 2,
                                                                    0, int(progressive.height) - 1);
                                    const int value = (progressive.pixels[size_t(source_y) * format.width + x] >> shift) & 255;
                                    sum += coefficients[tap] * value;
                                }
                                const int round = coefficients.size() > 2 ? 2048 : 0;
                                expected |= uint32_t(std::clamp((sum + round) / 4096, 0, 255)) << shift;
                            }
                            check(output.pixels[size_t(y) * output.width + x] == expected,
                                  "row-wise downscale matches the scalar YADIF reference at edges and odd widths");
                        }
                    }
                }
            }
            const auto info = output_info(format, {}, settings, "auto", true, false, single, half);
            check(info.height == format.height / 2 && info.width == format.width &&
                  info.fps == 60000.0 / 1001 && info.dar == 4.0f / 3,
                  "downscale reports half height and NTSC field rate");
        }
    }
    Processor processor;
    Processing settings{"interlaced", "yadif2x_downscale", "tff"};
    auto sample = grayscale(format.width, format.height, 80);
    settings.crop = {1, -1};
    auto frames = processor.video(format, sample, settings, now, single, half);
    check(frames[0]->width == 18 && frames[0]->height == 11 && frames[0]->pixels.front() == 0,
          "crop still uses output pixels after downscale");
    settings.crop = {};
    settings.scan = "progressive";
    frames = processor.video(format, sample, settings, now, single, half);
    check(frames.size() == 1 && frames[0]->height == format.height,
          "progressive scan leaves the input height and frame rate alone");

    Processor unstabilized, stabilized;
    Processing anti_flicker{"interlaced", "yadif2x_downscale", "tff"};
    check(!anti_flicker.downscale_reduce_flicker && anti_flicker.reduce_flicker,
          "240p adaptive anti-flicker defaults off independently of legacy field reduction");
    for (const auto opposite : {uint8_t{80}, uint8_t{80}, uint8_t{90}}) {
        sample = grayscale(format.width, format.height, 60);
        for (unsigned y = 1; y < format.height; y += 2)
            std::fill_n(sample.data.begin() + size_t(y) * format.pitch, format.pitch, opposite);
        anti_flicker.downscale_reduce_flicker = false;
        frames = unstabilized.video(format, sample, anti_flicker, now, single, half);
        anti_flicker.downscale_reduce_flicker = true;
        const auto stable = stabilized.video(format, sample, anti_flicker, now, single, half);
        if (opposite == 90)
            check(stable[0]->pixels.front() == 0x4b4b4b && stable[0]->pixels != frames[0]->pixels,
                  "240p adaptive anti-flicker can substitute stationary opposite-field pixels");
    }

    processor.reset();
    format.one_field = true;
    format.height /= 2;
    format.fps *= 2;
    settings.scan = "interlaced";
    sample = grayscale(format.width, format.height, 80);
    for (int i = 0; i < 4; ++i) {
        sample.parity = i % 2;
        frames = processor.video(format, sample, settings, now, single, half);
        check(frames.size() == 1 && frames[0]->height == format.height && frames[0]->pixels.front() == 0x505050,
              "single-field downscale emits one output per input without lookahead");
    }
    const auto info = output_info(format, {}, settings, "auto", true, false, single, half);
    check(info.height == format.height && info.fps == format.fps, "single-field downscale keeps the field rate");
}

void early_field_checks() {
    using namespace capture;
    VideoFormat format;
    format.width = 16;
    format.height = 8;
    format.pitch = format.width * 4;
    format.pixel = Pixel::Bgr32;
    format.fps = 30;
    const auto now = Clock::now();
    bool single{}, half{};
    for (const auto& mode : {Processing{"extract", "bob", "tff"},
                             Processing{"interlaced", "mad", "tff"},
                             Processing{"interlaced", "yadif2x", "tff"}}) {
        Processor batch, early;
        for (int i = 0; i < 5; ++i) {
            auto sample = grayscale(format.width, format.height, 60);
            for (unsigned y = 0; y < format.height; ++y)
                std::fill_n(sample.data.begin() + y * format.pitch, format.pitch, uint8_t(30 + y * 10 + i * 4));
            const auto expected = batch.video(format, sample, mode, now, single, half);
            std::shared_ptr<Frame> first;
            const auto actual = early.video(format, sample, mode, now, single, half,
                [&](const std::shared_ptr<Frame>& frame) {
                    check(!first, "paired input publishes only one field early");
                    first = frame;
                });
            check(actual.size() == 2 && first == actual[0], "early callback publishes the first field of a pair");
            check(actual[0]->pixels == expected[0]->pixels && actual[1]->pixels == expected[1]->pixels,
                  "early and batch paths reconstruct identical pixels");
        }
        auto cropped = mode;
        cropped.crop.left = 1;
        const auto sample = grayscale(format.width, format.height, 60);
        const auto must_wait = [](const std::shared_ptr<Frame>&) { check(false, "cropping requires the batch path"); };
        const auto fields = early.video(format, sample, cropped, now, single, half, must_wait);
        check(fields.size() == 2 && fields[0]->width == format.width - 1 && fields[1]->width == format.width - 1,
              "manual crop is applied before output of both fields");
        cropped.crop = {0, 0, 0, 0, CropAction::Detect, 1};
        early.configure_crop(cropped.crop, now);
        early.video(format, sample, cropped, now, single, half, must_wait);
    }
}
}

int main() {
    using namespace capture;
    crop_checks();
    yadif_checks();
    extraction_edge_lock_checks();
    downscale_checks();
    early_field_checks();

    VideoFormat video;
    video.width = 2;
    video.height = 4;
    video.pitch = 4;
    video.pixel = Pixel::Yuy2;
    video.fps = 30000.0 / 1001;
    video.interlaced = true;
    video.first_parity = 0;
    Sample paired;
    paired.start = 100000;
    paired.data = {16,128,16,128, 235,128,235,128, 16,128,16,128, 235,128,235,128};
    Processor processor;
    bool single{}, half{};
    auto now = Clock::now();
    Processing processing{"extract","bob","auto"};
    auto frames = processor.video(video, paired, processing, now, single, half);
    check(frames.size() == 2 && !single && !half, "two outputs from a paired 480i-like sample");
    check(frames[0]->width == 2 && frames[0]->height == 2, "field extraction preserves width");
    check(frames[0]->pixels.front() == 0 && frames[1]->pixels.front() == 0x00ffffff,
          "limited-range normalization and TFF field order");
    check(frames[0]->due < frames[1]->due && frames[0]->pts < frames[1]->pts,
          "distinct field deadlines and timestamps");

    processing.order = "bff";
    processor.reset();
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames[0]->pixels.front() == 0x00ffffff && frames[1]->pixels.front() == 0,
          "BFF inverts field delivery order");
    const auto dar = output_info(video, {}, processing, "4_3", true, false, false, false);
    check(dar.height == 2 && dar.width == 2 && dar.dar == 4.0f / 3 && dar.fps == video.fps * 2,
          "fixed display aspect and field rate independent of output dimensions");

    // A still horizontal detail can be bright on one parity and dark on the other.
    processing = {"extract","bob","tff"};
    processor.reset();
    processor.video(video, paired, processing, now, single, half);
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames.size() == 2 && frames.back()->pixels.front() == 0,
          "field extraction stabilizes stationary alternating detail without blending");
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames.size() == 2 && frames[0]->pixels == frames[1]->pixels,
          "stationary field extraction keeps both output field times with the same image");
    auto moving = paired;
    moving.data = {235,128,235,128, 16,128,16,128, 235,128,235,128, 16,128,16,128};
    frames = processor.video(video, moving, processing, now, single, half);
    check(frames[0]->pixels.front() == 0x00ffffff && frames[1]->pixels.front() == 0,
          "moving fields remain separate without temporal blending");
    auto shifted_line = paired;
    shifted_line.data = {235,128,235,128, 16,128,16,128, 16,128,16,128, 235,128,235,128};
    processor.reset();
    for (int i = 0; i < 2; ++i) processor.video(video, shifted_line, processing, now, single, half);
    frames = processor.video(video, shifted_line, processing, now, single, half);
    check(frames.size() == 2 && frames[0]->pixels == frames[1]->pixels &&
          frames[0]->pixels == std::vector<uint32_t>({0x00ffffff, 0x00ffffff, 0, 0}),
          "a stationary line shifted in the other field leaves no ghost on the line below");
    processing.order = "bff";
    processor.reset();
    for (int i = 0; i < 2; ++i) processor.video(video, shifted_line, processing, now, single, half);
    frames = processor.video(video, shifted_line, processing, now, single, half);
    check(frames.size() == 2 && frames[0]->pixels == frames[1]->pixels &&
          frames[0]->pixels == std::vector<uint32_t>({0, 0, 0x00ffffff, 0x00ffffff}),
          "BFF uses the bottom field for stable stationary detail");
    processing.order = "tff";
    processing.reduce_flicker = false;
    processor.reset();
    processor.video(video, paired, processing, now, single, half);
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames[0]->pixels.front() == 0 && frames[1]->pixels.front() == 0x00ffffff,
          "turning flicker reduction off preserves raw extracted fields");
    auto repeated_rows = paired;
    repeated_rows.data = {16,128,16,128, 16,128,16,128, 235,128,235,128, 235,128,235,128};
    processing.reduce_flicker = true;
    processor.reset();
    for (int i = 0; i < 2; ++i) processor.video(video, repeated_rows, processing, now, single, half);
    frames = processor.video(video, repeated_rows, processing, now, single, half);
    check(frames[0]->pixels == frames[1]->pixels &&
          frames[0]->pixels == std::vector<uint32_t>({0, 0, 0x00ffffff, 0x00ffffff}),
          "matching 240p fields retain their original line detail");

    processing = {"interlaced","bob","tff"};
    processor.reset();
    for (int i = 0; i < 2; ++i) processor.video(video, paired, processing, now, single, half);
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames.size() == 2 && frames[0]->pixels == frames[1]->pixels &&
          frames[0]->pixels.front() == 0 && frames[0]->pixels[2] == 0x00ffffff,
          "Bob preserves the same detail at both field times in a still area");
    frames = processor.video(video, moving, processing, now, single, half);
    check(frames[0]->pixels[2] == 0x00ffffff && frames[1]->pixels.front() == 0,
          "Bob interpolates moving fields independently");

    processing = {"progressive","mad","bff"};
    processor.reset();
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames.size() == 1 && frames[0]->height == 4 && frames[0]->pixels[2] == 0x00ffffff,
          "progressive bypass preserves rows and ignores field settings");

    processing = {"interlaced","weave","tff"};
    processor.reset();
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames.size() == 1 && frames[0]->height == 4 && frames[0]->pixels[2] == 0x00ffffff,
          "paired weave preserves corresponding lines");

    processing = {"interlaced","bob","tff"};
    video.one_field = true;
    Sample compact;
    compact.parity = 0;
    compact.data = {235,128,235,128, 235,128,235,128};
    processor.reset();
    frames = processor.video(video, compact, processing, now, single, half);
    check(frames.size() == 1 && single && frames[0]->height == 4, "compact single field with frame geometry");
    const auto compact_info = output_info(video, {}, processing, "par", false, false, single, half);
    check(compact_info.height == frames[0]->height && compact_info.fps == video.fps,
          "single field rate is not doubled");

    video.one_field = false;
    Sample invalid;
    invalid.data = {0, 1};
    frames = processor.video(video, invalid, processing, now, single, half);
    check(frames.empty(), "reject truncated input");

    AudioFormat mono{44100, 16, 16, 1, 2, false};
    Sample audio;
    audio.data = {0xff, 0x7f, 0, 0x80, 0x01};
    auto pcm = audio_pcm(mono, audio);
    check(pcm == std::vector<int16_t>({32767, 32767, -32768, -32768}), "PCM duplication and incomplete sample");
    auto av = output_info(video, mono, processing, "auto", false, true, false, false);
    check(av.sample_rate == 44100, "preserve 44.1 kHz");
    std::cout << "DirectShow processing regression checks passed\n";
}
