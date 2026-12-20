#include "processing.hpp"
#include "profile.hpp"
#include "timing.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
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
    processing.flicker = FlickerReduction::Off;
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
        edge_lock.flicker = FlickerReduction::EdgeLock;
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

void common_flicker_checks() {
    using namespace capture;
    VideoFormat format;
    format.width = 12;
    format.height = 16;
    format.pitch = format.width * 4;
    format.pixel = Pixel::Bgr32;
    format.fps = 30;
    const auto now = Clock::now();
    bool single{}, half{};
    for (const int parity : {0, 1}) {
        Processor off, adaptive, locked;
        Processing settings{"interlaced", "weave", parity ? "bff" : "tff"};
        const auto fixture = [&](uint8_t moving) {
            auto sample = grayscale(format.width, format.height, moving);
            for (unsigned y = 0; y < format.height; ++y) {
                const auto value = y / 2 >= (int(y % 2) == parity ? 3u : 4u) ? 220 : 20;
                std::fill_n(sample.data.begin() + size_t(y) * format.pitch, 6 * 4, uint8_t(value));
            }
            return sample;
        };
        for (int i = 0; i < 3; ++i) {
            auto sample = fixture(i % 2 ? 150 : 60);
            sample.discontinuity = i == 2;
            settings.flicker = FlickerReduction::Off;
            const auto baseline = off.video(format, sample, settings, now, single, half);
            settings.flicker = FlickerReduction::Adaptive;
            const auto softened = adaptive.video(format, sample, settings, now, single, half);
            settings.flicker = FlickerReduction::EdgeLock;
            const auto stabilized = locked.video(format, sample, settings, now, single, half);
            check(baseline.size() == 1 && softened.size() == 1 && stabilized.size() == 1 &&
                baseline[0]->height == format.height && stabilized[0]->due == baseline[0]->due,
                "common Weave options preserve geometry and one output per field pair");
            const auto repaired = size_t(6 + 1 - parity) * format.width;
            check(baseline[0]->pixels[repaired] == 0x141414 &&
                softened[0]->pixels[repaired] == (i == 1 ? 0x787878u : 0x141414u) &&
                stabilized[0]->pixels[repaired] == (i == 1 ? 0xdcdcdcu : 0x141414u) &&
                stabilized[0]->pixels[repaired + 10] == baseline[0]->pixels[repaired + 10],
                "Weave repairs stationary displaced edges while preserving moving pixels and resetting on discontinuity");
        }

        auto field_format = format;
        field_format.height /= 2;
        field_format.one_field = true;
        field_format.fps *= 2;
        locked.reset();
        for (int i = 0; i < 6; ++i) {
            auto sample = grayscale(field_format.width, field_format.height, 60);
            sample.parity = (i + parity) % 2;
            const auto frames = locked.video(field_format, sample, settings, now, single, half);
            check(frames.size() == size_t(i % 2), "Weave retains nonoverlapping pairs in single-field capture");
        }
    }
    for (const auto* method : {"bob", "mad"}) {
        Processor off, adaptive, locked;
        Processing settings{"interlaced", method, "tff"};
        for (int i = 0; i < 3; ++i) {
            auto sample = grayscale(format.width, format.height, 30);
            for (unsigned y = 5; y < format.height; ++y)
                std::fill_n(sample.data.begin() + size_t(y) * format.pitch, format.pitch, uint8_t(210));
            // One neighboring line changes in the right half. The captured
            // opposite line and the current source line at y=4 remain static.
            std::fill_n(sample.data.begin() + size_t(6) * format.pitch + 6 * 4, 6 * 4, uint8_t(i == 2 ? 140 : 210));
            settings.flicker = FlickerReduction::Off;
            const auto baseline = off.video(format, sample, settings, now, single, half);
            settings.flicker = FlickerReduction::Adaptive;
            const auto stable = adaptive.video(format, sample, settings, now, single, half);
            settings.flicker = FlickerReduction::EdgeLock;
            const auto sharp = locked.video(format, sample, settings, now, single, half);
            check(baseline.size() == 2 && stable.size() == 2 && sharp.size() == 2 &&
                sharp[0]->height == format.height && sharp[1]->due == baseline[1]->due,
                "field-rate anti-flicker retains both outputs and their timing");
            if (i == 2) {
                const size_t row = size_t(5) * format.width;
                check(stable[0]->pixels[row + 8] == 0xd2d2d2 &&
                    stable[0]->pixels[row + 8] != baseline[0]->pixels[row + 8],
                    "Adaptive preserves a stationary opposite line beside movement");
                if (settings.method == "bob")
                    check(sharp[0]->pixels[row + 1] == 0xd2d2d2 &&
                        sharp[0]->pixels[row + 1] != baseline[0]->pixels[row + 1],
                        "Edge Lock corrects Bob interpolation at a static edge");
                check(sharp[0]->pixels[row + 8] == baseline[0]->pixels[row + 8],
                    "Edge Lock leaves interpolated pixels near motion alone");
            }
        }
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
            Processing settings{"interlaced", "yadif2x", order};
            settings.scale = {0, -1, ScaleFit::Stretch, filter, true};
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
            auto info = output_info(format, {}, settings, "auto", true, false, single, half);
            apply_scale_size(info, settings, "auto");
            check(info.height == format.height / 2 && info.width == format.width &&
                  info.fps == 60000.0 / 1001 && info.dar == 4.0f / 3,
                  "downscale reports half height and NTSC field rate");
        }
    }
    Processor processor;
    Processing settings{"interlaced", "yadif2x", "tff"};
    settings.scale = {0, -1, ScaleFit::Stretch, DownscaleFilter::Box, true};
    auto sample = grayscale(format.width, format.height, 80);
    settings.crop = {1, -1};
    auto frames = processor.video(format, sample, settings, now, single, half);
    check(frames[0]->width == 18 && frames[0]->height == 11 && frames[0]->pixels.front() == 0,
          "crop still uses output pixels after downscale");
    settings.crop = {};
    settings.scan = "progressive";
    frames = processor.video(format, sample, settings, now, single, half);
    check(frames.size() == 1 && frames[0]->height == format.height / 2,
          "independent scaling can halve progressive height without doubling the frame rate");

    Processor unstabilized, stabilized;
    Processing anti_flicker{"interlaced", "yadif2x", "tff"};
    anti_flicker.scale = settings.scale;
    for (const auto opposite : {uint8_t{80}, uint8_t{80}, uint8_t{90}}) {
        sample = grayscale(format.width, format.height, 60);
        for (unsigned y = 1; y < format.height; y += 2)
            std::fill_n(sample.data.begin() + size_t(y) * format.pitch, format.pitch, opposite);
        anti_flicker.flicker = FlickerReduction::Off;
        frames = unstabilized.video(format, sample, anti_flicker, now, single, half);
        anti_flicker.flicker = FlickerReduction::Adaptive;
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
    auto info = output_info(format, {}, settings, "auto", true, false, single, half);
    apply_scale_size(info, settings, "auto");
    check(info.height == format.height && info.fps == format.fps, "single-field downscale keeps the field rate");
}

void general_scale_checks() {
    using namespace capture;
    const auto now = Clock::now();
    Processor processor;
    VideoFormat format;
    format.width = 640;
    format.height = 400;
    format.pitch = 640 * 4;
    format.pixel = Pixel::Bgr32;
    format.fps = 70;
    bool single{}, half{};
    Processing settings{"progressive", "bob", "tff"};
    settings.scale.height = -1;
    auto sample = grayscale(640, 400, 80);
    auto frame = processor.video(format, sample, settings, now, single, half).front();
    auto info = output_info(format, {}, settings, "auto", false, false, single, half);
    apply_scale_size(info, settings, "auto");
    check(frame->width == 640 && frame->height == 200 && frame->pts == sample.start &&
          info.fps == 70 && info.height == 200 && std::abs(info.dar - 1.6f) < 0.001f,
          "400p70 halves the height without changing content timing or automatic DAR");

    format.width = 11;
    format.height = 9;
    format.pitch = format.width * 4;
    sample = grayscale(11, 9, 80);
    settings.scale = {7, 4, ScaleFit::Stretch};
    for (const auto filter : {DownscaleFilter::Even, DownscaleFilter::Odd, DownscaleFilter::Box,
                              DownscaleFilter::Bicubic, DownscaleFilter::Lanczos2, DownscaleFilter::Spline36}) {
        settings.scale.filter = filter;
        frame = processor.video(format, sample, settings, now, single, half).front();
        check(frame->width == 7 && frame->height == 4 && frame->pixels == std::vector<uint32_t>(28, 0x505050),
              "all arbitrary-ratio filters preserve DC at odd dimensions and clamped edges");
    }
    settings.scale = {6, 7, ScaleFit::Pad};
    frame = processor.video(format, sample, settings, now, single, half).front();
    check(frame->pixels.front() == 0 && frame->pixels[6] == 0x505050 && frame->pixels.back() == 0,
          "pad centers the fitted picture without enlarging it");
    settings.scale.fit = ScaleFit::Crop;
    frame = processor.video(format, sample, settings, now, single, half).front();
    check(frame->pixels == std::vector<uint32_t>(42, 0x505050), "center crop fills the entire output");
    settings.crop = {0, 1, 0, 0};
    settings.scale = {-1, 1000, ScaleFit::Stretch};
    frame = processor.video(format, sample, settings, now, single, half).front();
    check(frame->before_scale_width == 10 && frame->width == 5 && frame->height == 9,
          "manual crop runs before scaling and large targets do not upscale");

    format.height = 8;
    sample = grayscale(11, 8, 0);
    for (unsigned y = 0; y < 8; ++y)
        std::fill_n(sample.data.begin() + size_t(y) * format.pitch, format.pitch, uint8_t(y * 20));
    settings.crop = {};
    for (const auto filter : {DownscaleFilter::Even, DownscaleFilter::Odd, DownscaleFilter::Box}) {
        settings.scale = {0, -1, ScaleFit::Stretch, filter};
        frame = processor.video(format, sample, settings, now, single, half).front();
        const auto offset = filter == DownscaleFilter::Even ? 0 : filter == DownscaleFilter::Odd ? 20 : 10;
        for (unsigned y = 0; y < 4; ++y)
            check((frame->pixels[y * frame->width] & 255) == y * 40 + offset,
                  "exact halves have fixed Even and Odd phases and area weights");
    }
    settings.scan = "extract";
    const auto pair = processor.video(format, sample, settings, now, single, half);
    check(pair.size() == 2 && pair[0]->height == 2 && pair[1]->height == 2 &&
          pair[0]->pts < pair[1]->pts, "independent scaling preserves field geometry and ordering");
    settings.scan = "interlaced";
    settings.method = "yadif2x";
    const auto combined = processor.video(format, sample, settings, now, single, half);
    check(combined[0]->height == 4 && combined[1]->height == 4,
          "independent half height applies once to YADIF output");
}

void color_checks() {
    using namespace capture;
    const auto now = Clock::now();
    Processor processor;
    VideoFormat format;
    format.width = 6;
    format.height = 2;
    format.pitch = 12;
    bool single{}, half{};
    Sample sample;
    for (int y = 0; y < 2; ++y) {
        const uint8_t row[]{48, 40, 112, 128, 48, 160, 112, 128, 48, 220, 112, 128};
        sample.data.insert(sample.data.end(), std::begin(row), std::end(row));
    }
    Processing settings{"progressive", "bob", "tff"};
    std::vector<uint32_t> packed;
    for (const auto pixel : {Pixel::Yuy2, Pixel::Uyvy}) {
        format.pixel = pixel;
        settings.color = {};
        const auto baseline = processor.video(format, sample, settings, now, single, half).front();
        settings.color.chroma_half_px = 4;
        auto shifted = processor.video(format, sample, settings, now, single, half).front();
        check(shifted->pixels[0] == baseline->pixels[0] && shifted->pixels[2] == baseline->pixels[0] &&
              shifted->pixels[3] == baseline->pixels[1] && shifted->pixels[4] == baseline->pixels[2],
              "two-luma-pixel chroma shift changes only the chroma source pair and clamps edges");
        settings.color.chroma_half_px = 2;
        const auto fractional = processor.video(format, sample, settings, now, single, half).front();
        check(fractional->pixels[2] != shifted->pixels[2] && fractional->pixels[2] != baseline->pixels[2],
              "fractional 4:2:2 chroma shift interpolates adjacent samples");
        if (packed.empty()) packed = fractional->pixels;
        else check(packed == fractional->pixels, "YUY2 and UYVY use the same chroma coefficients");
        if (pixel == Pixel::Yuy2)
            for (size_t i = 0; i < sample.data.size(); i += 2) std::swap(sample.data[i], sample.data[i + 1]);
    }
    for (const auto range : {1, 2}) {
        settings.range = range;
        settings.color = {};
        settings.color.saturation = 0;
        const auto gray = processor.video(format, sample, settings, now, single, half).front();
        check((gray->pixels[1] & 255) * 0x010101 == gray->pixels[1],
              "zero saturation removes YUV chroma in both signal ranges");
        settings.color.black = 32;
        const auto black = processor.video(format, sample, settings, now, single, half).front();
        check(black->pixels[0] < gray->pixels[0], "black-level correction acts before RGB clipping");
        settings.color.saturation = 100;
        settings.color.hue = 90;
        const auto rotated = processor.video(format, sample, settings, now, single, half).front();
        check(rotated->pixels[1] != gray->pixels[1], "hue rotation restores a chromatic result");
    }
    format.pixel = Pixel::Bgr32;
    format.pitch = 24;
    settings.range = 0;
    const auto rgb = processor.video(format, grayscale(6, 2, 90), settings, now, single, half).front();
    check(rgb->pixels == std::vector<uint32_t>(12, 0x5a5a5a), "YUV corrections leave RGB capture untouched");
    format.pixel = Pixel::Nv12;
    format.pitch = 6;
    Sample planar;
    planar.data = {48,112,48,112,48,112,48,112,48,112,48,112,40,128,160,128,220,128};
    settings.color = {};
    const auto nv12 = processor.video(format, planar, settings, now, single, half).front();
    settings.color.chroma_half_px = 4;
    const auto nv12_shift = processor.video(format, planar, settings, now, single, half).front();
    check(nv12->pixels == nv12_shift->pixels, "4:2:2 chroma offset leaves NV12 siting untouched");
    settings.color.saturation = 0;
    const auto nv12_gray = processor.video(format, planar, settings, now, single, half).front();
    check(nv12_gray->pixels[1] != nv12->pixels[1] &&
          (nv12_gray->pixels[1] & 255) * 0x010101 == nv12_gray->pixels[1],
          "NV12 supports YUV color corrections before RGB conversion");
}

void yadif_edge_lock_checks() {
    using namespace capture;
    const auto now = Clock::now();
    VideoFormat format;
    format.width = 16;
    format.height = 12;
    format.pitch = 64;
    format.pixel = Pixel::Bgr32;
    format.fps = 30;
    bool single{}, half{};
    for (const auto* order : {"tff", "bff"}) {
        for (const auto filter : {DownscaleFilter::Even, DownscaleFilter::Odd, DownscaleFilter::Box,
                                  DownscaleFilter::Bicubic, DownscaleFilter::Lanczos2, DownscaleFilter::Spline36}) {
            Processor reference, experimental;
            Processing original{"interlaced", "yadif2x", order};
            original.scale = {0, -1, ScaleFit::Stretch, filter, true};
            auto locked = original;
            locked.flicker = FlickerReduction::EdgeLock;
            for (int i = 0; i < 7; ++i) {
                auto sample = grayscale(16, 12, 0);
                sample.start += 333333 * i;
                sample.discontinuity = i == 6;
                for (int y = 0; y < 12; ++y) {
                    auto row = sample.data.begin() + y * format.pitch;
                    std::fill_n(row, 8 * 4, uint8_t(y >= 5 ? 180 : 40)); // static HUD edge
                    std::fill_n(row + 8 * 4, 8 * 4, uint8_t(y >= (i % 3) + 5 ?
                                                           130 + 18 * i : 10 + 18 * i));
                }
                const auto baseline = reference.video(format, sample, original, now, single, half);
                const auto result = experimental.video(format, sample, locked, now, single, half);
                check(result.size() == 2 && result[0]->pts == baseline[0]->pts &&
                      result[1]->pts == baseline[1]->pts, "Edge Lock keeps both field times");
                for (size_t field = 0; field < result.size(); ++field) {
                    if (sample.discontinuity)
                        check(result[field]->pixels == baseline[field]->pixels,
                              "Edge Lock cannot reuse stale temporal history after a discontinuity");
                    for (unsigned y = 0; y < 6; ++y)
                        for (unsigned x = 8; x < 16; ++x)
                            check(result[field]->pixels[y * 16 + x] == baseline[field]->pixels[y * 16 + x],
                                  "Edge Lock leaves moving portions to YADIF for either field order");
                }
                if (i > 1 && !sample.discontinuity &&
                    (filter == DownscaleFilter::Even || filter == DownscaleFilter::Odd)) {
                    const auto phase = filter == DownscaleFilter::Odd ? 1 : 0;
                    const auto index = size_t(2) * 16;
                    const auto value = phase ? 0xb4b4b4u : 0x282828u;
                    check(result[0]->pixels[index] == value && result[1]->pixels[index] == value,
                          "fixed nearest phase preserves the actual static edge on both fields");
                }
            }
        }
    }
}

void frame_sync_checks() {
    using namespace capture;
    using namespace std::chrono;
    using Seconds = duration<double>;
    const auto origin = Clock::time_point{} + seconds(1);
    const auto time = [&](double elapsed) {
        return origin + duration_cast<Clock::duration>(Seconds(elapsed));
    };
    for (const double input : {70.0, 50.0, 60000.0 / 1001}) {
        FrameSync sync;
        uint64_t missed{};
        const auto frames = size_t(std::ceil(120 * input));
        std::vector<Clock::time_point> stamps;
        for (size_t i = 0; i < frames; ++i)
            stamps.push_back(sync.presentation(int64_t(std::llround(i * 10000000.0 / input)),
                time(i / input + (i % 2 ? 0.001 : 0)), input, 60, 0, true));
        check(std::abs(Seconds(stamps.front() - origin).count() - 1.0 / 60) < 1e-6,
              "buffered synchronization adds exactly one output period to the first frame");
        sync.slot_origin = stamps.front();
        size_t current = 0, repeated = 0, dropped = 0, next = 0, outputs = 0;
        for (int tick = 0; tick < 14400; ++tick) {
            const auto slot = sync.slot(sync.slot_origin + duration_cast<Clock::duration>(Seconds(tick / 120.0)) +
                                        microseconds(1), 60, missed);
            if (!slot) continue;
            while (next < stamps.size() && stamps[next] <= *slot + microseconds(1)) ++next;
            const auto eligible = next - current;
            if (eligible > 1) dropped += eligible - 1;
            if (!eligible) ++repeated;
            current = next;
            ++outputs;
        }
        check(outputs == 7200 && missed == 0, "120 Hz callbacks produce exactly one slot per 60 Hz period");
        const int difference = int(std::lround(120 * (input - 60)));
        check(std::abs(int(dropped) - std::max(0, difference)) <= 1 &&
              std::abs(int(repeated) - std::max(0, -difference)) <= 1,
              "70/50/59.94 to 60 fps follow the expected long-term drop and repeat ratios");
        check(sync.slot(sync.slot_origin + seconds(121), 60, missed) && missed >= 60,
              "a frontend pause skips historical slots without waiting on a backlog");
    }
    FrameSync sync;
    check(sync.presentation(-1, origin, 60, 60, -30, false) == origin + milliseconds(30),
          "minimum mode falls back to arrival and preserves the video sync offset");
    sync.presentation(5000, origin, 60, 60, 0, false);
    check(sync.presentation(100, time(0.017), 60, 60, 0, false) == time(0.017),
          "invalid or restarted timestamps reset the source epoch");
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
                             Processing{"interlaced", "yadif2x", "tff"},
                             Processing{"interlaced", "yadif2x", "bff", 0, 0, FlickerReduction::Default, {},
                                        {0, -1, ScaleFit::Stretch, DownscaleFilter::Box, true}}}) {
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
        cropped.crop = {1, -2, 1, -1};
        const auto sample = grayscale(format.width, format.height, 60);
        const auto expected = batch.video(format, sample, cropped, now, single, half);
        std::shared_ptr<Frame> first;
        const auto fields = early.video(format, sample, cropped, now, single, half,
            [&](const std::shared_ptr<Frame>& frame) { first = frame; });
        check(fields.size() == 2 && first == fields[0] && first->width == format.width + 1 &&
              first->pixels.front() == 0 && first->pts == expected[0]->pts,
              "signed manual crop and PTS are present at the early callback");
        for (size_t i = 0; i < fields.size(); ++i)
            check(fields[i]->pixels == expected[i]->pixels && fields[i]->pts == expected[i]->pts,
                  "both early cropped fields match the batch path");
        const auto must_wait = [](const std::shared_ptr<Frame>&) { check(false, "auto crop scans both fields"); };
        cropped.crop = {0, 0, 0, 0, CropAction::Detect, 1};
        early.configure_crop(cropped.crop, now);
        early.video(format, sample, cropped, now, single, half, must_wait);
    }

    format.width = 64;
    format.height = 48;
    format.pitch = 256;
    auto bordered = grayscale(64, 48, 12);
    for (int y = 6; y < 42; ++y)
        std::fill_n(bordered.data.begin() + (y * 64 + 8) * 4, 48 * 4, uint8_t(128));
    Processing detect{"extract", "bob", "bff"};
    detect.crop = {0, 0, 0, 0, CropAction::Detect, 1};
    Processor processor;
    processor.configure_crop(detect.crop, now);
    const auto must_wait = [](const std::shared_ptr<Frame>&) { check(false, "both fields are needed during a scan"); };
    for (int i = 0; i < 16; ++i) processor.video(format, bordered, detect, now, single, half, must_wait);
    check(processor.take_crop_result(now) == CropResult::Detected, "paired crop locks after 16 agreeing samples");
    std::shared_ptr<Frame> first;
    const auto on_first = [&](const std::shared_ptr<Frame>& frame) { first = frame; };
    auto fields = processor.video(format, bordered, detect, now, single, half, on_first);
    check(first == fields.front() && first->width == 48 && first->height == 18 &&
          fields.back()->pixels == first->pixels, "locked auto crop publishes the first field early at locked geometry");
    ++detect.crop.revision;
    processor.configure_crop(detect.crop, now);
    fields = processor.video(format, bordered, detect, now, single, half, must_wait);
    check(fields.front()->width == 48, "rescan keeps the last locked geometry while it waits for both fields");
    processor.take_crop_result(now + std::chrono::seconds(5));
    format.width = 68;
    format.pitch = 272;
    fields = processor.video(format, grayscale(68, 48, 128), detect, now, single, half, on_first);
    check(first == fields.front() && first->width == 68, "a geometry change invalidates a locked viewport");
}

void timing_checks() {
    using namespace capture;
    using namespace std::chrono_literals;
    const auto ready = Clock::time_point{} + 1000ms;
    constexpr auto period = 16ms;
    check(balanced_due(ready, {}, period, true, true) == ready + 2ms &&
          balanced_due(ready, ready - 6ms, period, true, true) == ready + 10ms &&
          balanced_due(ready, ready - 24ms, period, true, true) == ready + 2ms &&
          balanced_due(ready, ready - 6ms, period, false, true) == ready, "Balanced preserves extraction phase rules");
    check(paced_due(Pacing::LowLatency, ready, {}, period) == ready &&
          paced_due(Pacing::Smooth, ready, {}, period) == ready + 18ms, "policy startup scheduling");
    check(paced_due(Pacing::LowLatency, ready, ready - 19ms, period) == ready - 3ms &&
          paced_due(Pacing::LowLatency, ready, ready, period) == ready + 16ms &&
          paced_due(Pacing::LowLatency, ready, ready + 1ms, period) == Clock::time_point{} &&
          paced_due(Pacing::LowLatency, ready, ready - 90ms, period) == ready, "low latency phase, burst and pause");
    check(paced_due(Pacing::Smooth, ready, ready + 12ms, period) == ready + 28ms &&
          paced_due(Pacing::Smooth, ready, ready + 24ms, period) == Clock::time_point{}, "smooth accepts bounded jitter");
    for (const auto policy : {Pacing::LowLatency, Pacing::Smooth}) {
        check(stale_prefix(policy, FieldSlot::First, 3, true, true) == 2 &&
              stale_prefix(policy, FieldSlot::First, 2, true, false) == 0 &&
              stale_prefix(policy, FieldSlot::First, 3, true, false) == 0 &&
              stale_prefix(policy, FieldSlot::Second, 4, true, true) == 0 &&
              stale_prefix(policy, FieldSlot::Single, 2, true, false) == 1, "late recovery preserves started pairs");
    }
    check(stale_prefix(Pacing::Balanced, FieldSlot::First, 2, true, false) == 1,
          "Balanced keeps existing late-drop behavior");
    TimingBucket bucket;
    check(bucket.take().count == 0, "empty timing window");
    for (int i = 100; i > 0; --i) bucket.add(i - 1);
    auto result = bucket.take();
    check(result.count == 100 && result.mean == 49.5 && result.p50 == 49 && result.p95 == 94 &&
          result.p99 == 98 && bucket.take().count == 0, "nearest rank percentiles and window reset");
    for (int i = 0; i < 1025; ++i) bucket.add(i);
    result = bucket.take();
    check(result.count == 1024 && result.mean == 512.5 && result.p50 == 512, "bounded timing window");
}

void capture_rate_checks() {
    using namespace capture;
    using namespace std::chrono;
    const auto origin = Clock::time_point{} + seconds(1);
    const auto feed = [&](RateObserver& observer, double fps, int count, bool has_pts, bool jitter) {
        for (int i = 0; i < count; ++i) {
            const auto pts = has_pts ? int64_t(std::llround(10000000.0 * i / fps)) : -1;
            const auto phase = jitter ? (i % 2 ? 0.0055 : -0.0055) : 0.0;
            observer.sample(pts, origin + duration_cast<Clock::duration>(duration<double>(i / fps + phase)),
                            false, fps);
        }
    };
    for (const double fps : {25.0, 30000.0 / 1001, 30.0, 50.0, 60000.0 / 1001, 60.0, 70.0}) {
        RateObserver observer;
        feed(observer, fps, int(22 * fps), true, true);
        const auto stats = observer.snapshot();
        const auto measured = observer.stable_rate();
        check(stats.pts.stable && std::abs(stats.pts.fps - fps) < 0.001 &&
              measured.first == fps && measured.second == RateNotice::Pts,
              "long-window PTS estimate distinguishes integer and fractional rates under arrival jitter");
    }
    RateObserver arrival_only;
    feed(arrival_only, 70, 1400, false, false);
    check(arrival_only.stable_rate().first == 0, "arrival-only timing requires a longer observation");
    arrival_only = {};
    feed(arrival_only, 70, 3100, false, false);
    check(arrival_only.stable_rate() == std::make_pair(70.0, RateNotice::Arrival) &&
          arrival_only.snapshot().missing_pts == 3100, "stable arrival rate fallback without PTS");
    RateObserver stuck_pts;
    for (int i = 0; i < 2600; ++i) {
        stuck_pts.sample(0, origin + duration_cast<Clock::duration>(duration<double>(i / 60.0)), false, 60);
    }
    check(stuck_pts.stable_rate() == std::make_pair(60.0, RateNotice::Arrival) &&
          stuck_pts.snapshot().invalid_pts == 2599, "repeated unusable timestamps allow the arrival fallback");

    RateObserver interrupted;
    for (int i = 0; i < 1440; ++i) {
        if (i == 700) continue;
        const auto pts = i == 20 ? 0 : int64_t(std::llround(10000000.0 * i / 60));
        interrupted.sample(pts, origin + duration_cast<Clock::duration>(duration<double>(i / 60.0)),
                           i == 1000, 60);
    }
    auto stats = interrupted.snapshot();
    check(stats.gaps >= 1 && stats.invalid_pts >= 1 && stats.discontinuities == 1 &&
          interrupted.stable_rate().first == 0, "missing frames, backward timestamps and discontinuities clear confidence");

    RateObserver inconsistent;
    for (int i = 0; i < 1700; ++i) {
        inconsistent.sample(int64_t(std::llround(10000000.0 * i / 60)),
            origin + duration_cast<Clock::duration>(duration<double>(i / 59.0)), false, 60);
    }
    check(inconsistent.snapshot().pts.stable && inconsistent.stable_rate().first == 0,
          "measured mode requires timestamp and arrival agreement");

    RateObserver long_run;
    feed(long_run, 60000.0 / 1001, 36000, true, true);
    check(long_run.stable_rate().first == 60000.0 / 1001 && rate_differs(60, 60000.0 / 1001),
          "fractional rate and mismatch remain distinguishable across many windows");

    VideoFormat format{};
    format.width = 640;
    format.height = 480;
    format.fps = 35;
    Processing extract{"extract", "bob", "tff"};
    check(output_info(format, {}, extract, "auto", false, false, false, false).fps == 70 &&
          output_info(format, {}, extract, "auto", false, false, true, false).fps == 35,
          "manual rate applies to incoming samples with the existing field multiplier");
}

void pcm_buffer_checks() {
    using namespace capture;
    const auto standard = pcm_buffer_plan(48000, 30, 0, 60, 800);
    check(standard.target_frames == 1440 && standard.startup_frames == 2240 &&
          standard.capacity_frames == 5760, "default PCM target, startup, and capacity");
    const auto negative = pcm_buffer_plan(48000, 20, -80, 60, 800);
    check(negative.target_frames == 960 && negative.startup_frames == 1760,
          "negative sync offset leaves the audio target alone");
    const auto positive = pcm_buffer_plan(44100, 50, 25, 50, 882);
    check(positive.target_frames == 3307 && positive.startup_frames == 4189 &&
          positive.capacity_frames == 6394, "44.1 kHz PCM with positive offset and a 50 Hz callback");
    const auto large = pcm_buffer_plan(48000, 100, 200, 30, 1600);
    check(large.target_frames == 14400 && large.startup_frames == 16000 &&
          large.capacity_frames >= large.startup_frames + 1600, "upper target leaves two callback blocks of capacity");
}

void profile_checks() {
    using namespace capture;
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() /
        ("directshow-profile-test-" + std::to_string(Clock::now().time_since_epoch().count()));
    check(fs::create_directory(root), "isolated profile fixtures directory");
    const auto profile_path = root / fs::u8path(u8"테스트.DSCAP");
    const auto write = [](const fs::path& path, const std::string& bytes) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), std::streamsize(bytes.size()));
        check(bool(out), "write profile fixture");
    };
    write(profile_path, "DSCAP 1\n");
    check(valid_profile(profile_path), "DSCAP UTF-8 and case-insensitive extension");
    write(profile_path, "\xef\xbb\xbf" "DSCAP 1\r\n");
    check(valid_profile(profile_path), "DSCAP UTF-8 BOM and CRLF");
    for (const auto& data : {std::string{}, std::string("DSCAP 2"), std::string("DSCAP 1\nextra"),
                            std::string("DSCAP 1\n\xff"), std::string(10000, 'x')}) {
        write(profile_path, data);
        check(!valid_profile(profile_path), "reject unsupported, invalid and oversized profiles");
    }
    check(!valid_profile(root / "missing.dscap"), "reject missing profile");
    const auto wrong_extension = root / "profile.txt";
    write(wrong_extension, "DSCAP 1\n");
    check(!valid_profile(wrong_extension), "reject unexpected profile extension");

    CropProfile profile{root / "store", profile_path.u8string()};
    Result result;
    result.catalog.selected_video = "camera";
    result.catalog.selected_input = "cvbs";
    result.catalog.selected_video_format = "format";
    result.video.width = 640;
    result.video.height = 480;
    result.video.fps = 30;
    const Processing processing{"extract", "bob", "tff"};
    const CropGeometry geometry{640, 240, 1, 0};
    const auto key = crop_profile_key(profile, result, processing, geometry);
    Processing previous_yadif{"interlaced", "yadif2x_downscale", "tff"};
    Processing current_yadif{"interlaced", "yadif2x", "tff"};
    current_yadif.scale = {0, -1, ScaleFit::Stretch, DownscaleFilter::Box, true};
    check(crop_profile_key(profile, result, previous_yadif, geometry) ==
        crop_profile_key(profile, result, current_yadif, geometry), "legacy combined crop record remains readable");
    CropViewport viewport{7, 11, 9, 13}, loaded{};
    check(load_viewport(profile, key, loaded, geometry) == CropResult::NoSavedViewport, "missing crop record");
    check(save_viewport(profile, key, viewport, geometry) == CropResult::Saved &&
          load_viewport(profile, key, loaded, geometry) == CropResult::Restored &&
          loaded.left == 7 && loaded.top == 11 && loaded.right == 9 && loaded.bottom == 13, "crop round trip");
    check(save_viewport(profile, key, {1, 2, 3, 4}, geometry) == CropResult::Saved &&
          load_viewport(profile, key, loaded, geometry) == CropResult::Restored && loaded.right == 3,
          "atomic replacement of the matching profile");
    auto other = profile;
    other.content_path.clear();
    check(crop_profile_key(other, result, processing, geometry) != key, "no-content has its own crop scope");
    other.content_path = (root / "other" / profile_path.filename()).u8string();
    check(crop_profile_key(other, result, processing, geometry) != key, "same basename has distinct crop scopes");
    auto different = result;
    different.catalog.selected_input = "svideo";
    check(crop_profile_key(profile, different, processing, geometry) != key &&
          crop_profile_key(profile, result, processing, {640, 240, 2, 0}) != key &&
          crop_profile_key(profile, result, processing, {640, 480, 1, 0}) != key,
          "route, effective scan and pre-crop geometry are matched");
    different = result;
    different.video.fps = 25;
    check(crop_profile_key(profile, different, processing, geometry) != key, "negotiated interval is matched");
    const auto record = profile.directory / ("viewport-" + stable_id(key) + ".txt");
    write(record, "DSCAP-CROP 1\nwrong-key\n1 2 3 4\n");
    check(load_viewport(profile, key, loaded, geometry) == CropResult::InvalidSavedViewport && loaded.right == 3,
          "key mismatch leaves existing viewport data untouched");
    write(record, "DSCAP-CROP 1\n" + key + "\n-1 0 0 0\n");
    check(load_viewport(profile, key, loaded, geometry) == CropResult::InvalidSavedViewport,
          "corrupt or out-of-range bounds are rejected");
    check(save_viewport({}, key, viewport, geometry) == CropResult::StorageUnavailable, "system directory required");

    Processor processor;
    VideoFormat format{};
    format.width = 64;
    format.height = 48;
    format.pitch = 256;
    format.pixel = Pixel::Bgr32;
    format.fps = 30;
    auto mode = processing;
    mode.crop.left = -3;
    const auto sample = grayscale(64, 48, 80);
    const auto now = Clock::now();
    bool single{}, half{};
    processor.video(format, sample, mode, now, single, half);
    check(processor.crop_geometry() == CropGeometry{64, 24, 1, 0} &&
          processor.restore_crop({8, 3, 8, 3}) && !processor.restore_crop({400, 0, 0, 0}),
          "restoring a validated viewport preserves the prior result on failure");
    auto frames = processor.video(format, sample, mode, now, single, half);
    check(frames.front()->width == 51 && frames.front()->height == 18 && processor.locked_crop()->left == 8,
          "manual correction is applied after the restored auto crop");
    mode.order = "bff";
    frames = processor.video(format, sample, mode, now, single, half);
    check(!processor.locked_crop() && frames.front()->width == 67,
          "crop is invalidated when the field layout changes despite identical geometry");

    for (const auto& path : {record, profile.directory, profile_path, wrong_extension, root})
        check(fs::remove(path), "remove isolated test fixture");
}
}

int main() {
    general_scale_checks();
    color_checks();
    yadif_edge_lock_checks();
    frame_sync_checks();
    using namespace capture;
    crop_checks();
    yadif_checks();
    extraction_edge_lock_checks();
    common_flicker_checks();
    downscale_checks();
    early_field_checks();
    timing_checks();
    capture_rate_checks();
    pcm_buffer_checks();
    profile_checks();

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
    processing.flicker = FlickerReduction::Off;
    processor.reset();
    processor.video(video, paired, processing, now, single, half);
    frames = processor.video(video, paired, processing, now, single, half);
    check(frames[0]->pixels.front() == 0 && frames[1]->pixels.front() == 0x00ffffff,
          "turning flicker reduction off preserves raw extracted fields");
    auto repeated_rows = paired;
    repeated_rows.data = {16,128,16,128, 16,128,16,128, 235,128,235,128, 235,128,235,128};
    processing.flicker = FlickerReduction::Adaptive;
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
