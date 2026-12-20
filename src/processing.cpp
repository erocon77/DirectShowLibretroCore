// SPDX-License-Identifier: GPL-3.0-or-later AND ISC

#include "processing.hpp"
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <emmintrin.h>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace capture {
namespace {
bool extraction(const Processing& options) { return options.scan == "extract"; }
bool downscale(const Processing& options) { return options.method == "yadif2x_downscale"; }
bool interlaced(const VideoFormat& format, const Processing& options) {
    return extraction(options) || options.scan == "interlaced" ||
           (options.scan == "auto" && format.interlaced);
}

uint32_t rgb(int r, int g, int b) {
    return (std::clamp(r, 0, 255) << 16) | (std::clamp(g, 0, 255) << 8) | std::clamp(b, 0, 255);
}

uint32_t yuv(int y, int u, int v, bool hd, bool full) {
    const int luma = full ? y * 256 : (y - 16) * 298;
    u -= 128;
    v -= 128;
    const int red = hd ? (full ? 403 : 459) : (full ? 359 : 409);
    const int green_u = hd ? (full ? 48 : 55) : (full ? 88 : 100);
    const int green_v = hd ? (full ? 120 : 136) : (full ? 183 : 208);
    const int blue = hd ? (full ? 475 : 541) : (full ? 454 : 516);
    return rgb((luma + red * v + 128) >> 8,
               (luma - green_u * u - green_v * v + 128) >> 8,
               (luma + blue * u + 128) >> 8);
}

uint32_t average(uint32_t a, uint32_t b) {
    return (a & b) + (((a ^ b) & 0xfefefeu) >> 1);
}

int luma(uint32_t value) {
    return (77 * int((value >> 16) & 255) + 150 * int((value >> 8) & 255) + 29 * int(value & 255)) >> 8;
}

std::shared_ptr<Frame> make_frame(unsigned width, unsigned height, Clock::time_point received, int64_t pts) {
    auto frame = std::make_shared<Frame>();
    frame->width = width;
    frame->height = height;
    frame->received = received;
    frame->due = received;
    frame->pts = pts;
    frame->pixels.resize(size_t(width) * height);
    return frame;
}

struct Field {
    std::shared_ptr<Frame> frame;
    int parity{};
};

struct Rect {
    int x{}, y{}, width{}, height{};
};

Rect detect_crop(const Frame& frame) {
    const int width = int(frame.width), height = int(frame.height);
    const auto active = [&](int line, bool row) {
        const int length = row ? width : height;
        const int step = std::max(1, length / 96);
        const int required = std::max(2, (length + step * 16 - 1) / (step * 16));
        int bright = 0;
        for (int i = step / 2; i < length; i += step) {
            const auto pixel = row ? size_t(line) * width + i : size_t(i) * width + line;
            if (luma(frame.pixels[pixel]) > 24 && ++bright >= required) return true;
        }
        return false;
    };
    const auto edge = [&](int length, bool row, bool reverse) {
        for (int inset = 0; inset <= crop_limit && inset + 1 < length; ++inset) {
            const int line = reverse ? length - 1 - inset : inset;
            if (active(line, row) && active(line + (reverse ? -1 : 1), row)) return inset;
        }
        return -1;
    };
    const int left = edge(width, false, false), right = edge(width, false, true);
    const int top = edge(height, true, false), bottom = edge(height, true, true);
    if (std::min({left, right, top, bottom}) < 0 ||
        width - left - right < width / 4 || height - top - bottom < height / 4)
        return {};
    return {left, top, width - left - right, height - top - bottom};
}

bool near_crop(const Rect& a, const Rect& b) {
    return std::abs(a.x - b.x) <= 2 && std::abs(a.y - b.y) <= 2 &&
        std::abs(a.x + a.width - b.x - b.width) <= 2 &&
        std::abs(a.y + a.height - b.y - b.height) <= 2;
}

Rect union_crop(const Rect& a, const Rect& b) {
    const int x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    return {x, y, std::max(a.x + a.width, b.x + b.width) - x,
                  std::max(a.y + a.height, b.y + b.height) - y};
}

std::shared_ptr<Frame> crop_frame(const std::shared_ptr<Frame>& frame, Rect rect) {
    if (!rect.x && !rect.y && rect.width == int(frame->width) && rect.height == int(frame->height))
        return frame;
    auto out = make_frame(rect.width, rect.height, frame->received, frame->pts);
    out->due = frame->due;
    const int x = std::max(0, rect.x), y = std::max(0, rect.y);
    const int right = std::min(int(frame->width), rect.x + rect.width);
    const int bottom = std::min(int(frame->height), rect.y + rect.height);
    if (x >= right) return out;
    for (int row = y; row < bottom; ++row) {
        const auto source = size_t(row) * frame->width + x;
        const auto target = size_t(row - rect.y) * out->width + (x - rect.x);
        std::copy_n(frame->pixels.data() + source, right - x, out->pixels.data() + target);
    }
    return out;
}

Rect adjust_edges(Rect rect, const Crop& crop) {
    const auto axis = [](int origin, int size, int trim_start, int trim_end) {
        auto start = origin + std::clamp(trim_start, -crop_limit, crop_limit);
        auto end = origin + size - std::clamp(trim_end, -crop_limit, crop_limit);
        if (start >= end) {
            start = std::clamp(start, origin, origin + size - 1);
            end = start + 1;
        }
        return std::pair{start, end - start};
    };
    const auto [x, width] = axis(rect.x, rect.width, crop.left, crop.right);
    const auto [y, height] = axis(rect.y, rect.height, crop.top, crop.bottom);
    return {x, y, width, height};
}

__m128i channels(uint32_t pixel) {
    return _mm_unpacklo_epi8(_mm_cvtsi32_si128(int(pixel)), _mm_setzero_si128());
}

__m128i absdiff(__m128i a, __m128i b) {
    return _mm_sub_epi16(_mm_max_epi16(a, b), _mm_min_epi16(a, b));
}

__m128i mean(__m128i a, __m128i b) {
    return _mm_srli_epi16(_mm_add_epi16(a, b), 1);
}

// CPU adaptation of OBS Studio deinterlace_base.effect, YADIF mode 0.
// Ruwen Hahn, John R. Bradley and Lain Bailey. See the OBS Studio notice in README.md.
template<bool edge>
uint32_t yadif_pixel(const uint32_t* upper, const uint32_t* lower, int x, int width,
    __m128i older, __m128i newer, __m128i previous_upper, __m128i previous_lower,
    __m128i above, __m128i below) {
    const auto load = [=](const uint32_t* row, int offset) {
        return channels(row[edge ? std::clamp(x + offset, 0, width - 1) : x + offset]);
    };
    const auto score = [&](int direction) {
        auto total = absdiff(load(lower, direction - 1), load(upper, -direction - 1));
        total = _mm_add_epi16(total, absdiff(load(lower, direction), load(upper, -direction)));
        return _mm_add_epi16(total, absdiff(load(lower, direction + 1), load(upper, -direction + 1)));
    };
    const auto up = load(upper, 0), down = load(lower, 0);
    const auto center = mean(older, newer);
    auto diff = _mm_max_epi16(_mm_srli_epi16(absdiff(older, newer), 1),
                             mean(absdiff(previous_upper, up), absdiff(previous_lower, down)));
    const auto to_up = _mm_sub_epi16(center, up), to_down = _mm_sub_epi16(center, down);
    const auto a = _mm_sub_epi16(below, down), b = _mm_sub_epi16(above, up);
    const auto maximum = _mm_max_epi16(_mm_max_epi16(to_up, to_down), _mm_min_epi16(a, b));
    const auto minimum = _mm_min_epi16(_mm_min_epi16(to_up, to_down), _mm_max_epi16(a, b));
    diff = _mm_max_epi16(diff, _mm_max_epi16(minimum, _mm_sub_epi16(_mm_setzero_si128(), maximum)));

    auto value = mean(up, down);
    // The original effect uses normalized channels and subtracts 1 from the vertical score.
    auto best = _mm_sub_epi16(score(0), _mm_set1_epi16(255));
    for (const int direction : {-1, 1}) {
        const auto near_score = score(direction);
        const auto near_better = _mm_cmpgt_epi16(best, near_score);
        best = _mm_min_epi16(best, near_score);
        auto prediction = mean(load(upper, direction), load(lower, -direction));
        value = _mm_or_si128(_mm_and_si128(near_better, prediction), _mm_andnot_si128(near_better, value));
        const auto far_score = score(direction * 2);
        const auto far_better = _mm_and_si128(near_better, _mm_cmpgt_epi16(best, far_score));
        best = _mm_or_si128(_mm_and_si128(far_better, far_score), _mm_andnot_si128(far_better, best));
        prediction = mean(load(upper, direction * 2), load(lower, -direction * 2));
        value = _mm_or_si128(_mm_and_si128(far_better, prediction), _mm_andnot_si128(far_better, value));
    }
    value = _mm_min_epi16(_mm_add_epi16(center, diff), _mm_max_epi16(_mm_sub_epi16(center, diff), value));
    return uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(value, value))) & 0xffffffu;
}

void yadif_line(uint32_t* output, const Field& anchor, const Field& past_same,
                const Field& older, const Field& newer, int y) {
    const int width = int(anchor.frame->width), height = int(anchor.frame->height);
    const auto row = [=](const Field& field, int index) {
        return field.frame->pixels.data() + size_t(std::clamp(index, 0, height - 1)) * width;
    };
    const int first = y / 2 - (anchor.parity == 1 ? 1 : 0);
    const auto* upper = row(anchor, first);
    const auto* lower = row(anchor, first + 1);
    const auto* past_upper = row(past_same, first);
    const auto* past_lower = row(past_same, first + 1);
    const auto* older_center = row(older, y / 2);
    const auto* newer_center = row(newer, y / 2);
    const auto* older_above = row(older, y / 2 - 1);
    const auto* newer_above = row(newer, y / 2 - 1);
    const auto* older_below = row(older, y / 2 + 1);
    const auto* newer_below = row(newer, y / 2 + 1);
    for (int x = 0; x < width; ++x) {
        const auto before = channels(older_center[x]), after = channels(newer_center[x]);
        const auto past_up = channels(past_upper[x]), past_down = channels(past_lower[x]);
        const auto above = mean(channels(older_above[x]), channels(newer_above[x]));
        const auto below = mean(channels(older_below[x]), channels(newer_below[x]));
        output[x] = x >= 3 && x < width - 3
            ? yadif_pixel<false>(upper, lower, x, width, before, after, past_up, past_down, above, below)
            : yadif_pixel<true>(upper, lower, x, width, before, after, past_up, past_down, above, below);
    }
}

// Half-pixel-centered 2:1 kernels: evaluate at (tap - center) / 2 to widen the
// support for antialiasing. Symmetric Q12 coefficients are normalized to 4096.
constexpr std::array<int16_t, 8> bicubic_weights{-48, -144, 464, 1776, 1776, 464, -144, -48}; // Catmull-Rom
constexpr std::array<int16_t, 8> lanczos2_weights{-36, -172, 477, 1779, 1779, 477, -172, -36};
constexpr std::array<int16_t, 12> spline36_weights{22, 39, -130, -234, 550, 1801, 1801, 550, -234, -130, 39, 22};

template<size_t Taps, typename Row>
void filter_half_height(Frame& output, const std::array<int16_t, Taps>& weights, Row row_at) {
    constexpr int first_offset = 1 - int(Taps / 2);
    const int last_row = int(output.height) * 2 - 1;
    const auto zero = _mm_setzero_si128();
    const auto round = _mm_set1_epi32(2048);
    std::array<__m128i, Taps> coefficients;
    for (size_t tap = 0; tap < Taps; ++tap)
        coefficients[tap] = _mm_set1_epi32(uint16_t(weights[tap]));

    for (unsigned y = 0; y < output.height; ++y) {
        std::array<const uint32_t*, Taps> rows;
        for (size_t tap = 0; tap < Taps; ++tap)
            rows[tap] = row_at(std::clamp(int(2 * y) + first_offset + int(tap), 0, last_row));
        auto* out = output.pixels.data() + size_t(y) * output.width;
        const auto filter_pixels = [&](unsigned x, bool pair) {
            auto first = round, second = round;
            for (size_t tap = 0; tap < Taps; ++tap) {
                const auto* pixels = rows[tap] + x;
                const auto packed = pair ? _mm_loadl_epi64(reinterpret_cast<const __m128i*>(pixels))
                                         : _mm_cvtsi32_si128(int(*pixels));
                const auto channels = _mm_unpacklo_epi8(packed, zero);
                first = _mm_add_epi32(first, _mm_madd_epi16(_mm_unpacklo_epi16(channels, zero), coefficients[tap]));
                second = _mm_add_epi32(second, _mm_madd_epi16(_mm_unpackhi_epi16(channels, zero), coefficients[tap]));
            }
            const auto scaled = _mm_packs_epi32(_mm_srai_epi32(first, 12), _mm_srai_epi32(second, 12));
            return _mm_packus_epi16(scaled, zero);
        };
        unsigned x = 0;
        for (; x + 1 < output.width; x += 2)
            _mm_storel_epi64(reinterpret_cast<__m128i*>(out + x), filter_pixels(x, true));
        if (x < output.width) out[x] = uint32_t(_mm_cvtsi128_si32(filter_pixels(x, false)));
    }
}
} // namespace

OutputInfo output_info(const VideoFormat& video, const AudioFormat& audio, const Processing& options,
                       const std::string& dar, bool analog, bool audio_enabled,
                       bool single_field, bool half_height) {
    OutputInfo info{};
    info.width = video.width ? video.width : 320;
    info.height = video.height ? video.height : 240;
    info.fps = video.fps > 0 ? video.fps : 60.0;
    info.sample_rate = audio.rate ? audio.rate : 48000;
    info.audio_enabled = audio_enabled;
    const bool has_fields = video.width && interlaced(video, options);
    if (has_fields) {
        const bool weave = !extraction(options) && options.method == "weave";
        if (single_field) {
            if (weave) info.fps /= 2.0;
        } else if (!weave) info.fps *= 2.0;
        if (extraction(options) || downscale(options)) {
            if (!half_height) info.height /= 2;
        } else if (half_height) info.height *= 2;
    }
    if (dar == "4_3") info.dar = 4.0f / 3;
    else if (dar == "5_4") info.dar = 5.0f / 4;
    else if (dar == "16_9") info.dar = 16.0f / 9;
    else if (dar == "16_10") info.dar = 16.0f / 10;
    else if (dar == "21_9") info.dar = 21.0f / 9;
    else if (dar == "par") info.dar = float(info.width) / info.height;
    else if (video.dar >= 0.2 && video.dar <= 8.0) info.dar = float(video.dar);
    else if (analog || !video.height) info.dar = 4.0f / 3;
    else info.dar = float(video.width) / (video.height * (has_fields && half_height ? 2 : 1));
    info.max_width = info.width + 2 * crop_limit;
    info.max_height = info.height + 2 * crop_limit;
    return info;
}

void apply_output_size(OutputInfo& info, const std::string& dar, unsigned width, unsigned height) {
    if (info.width == width && info.height == height) return;
    if (dar == "par") info.dar = float(width) / height;
    else if (dar == "auto")
        info.dar *= (float(width) / height) / (float(info.width) / info.height);
    info.width = width;
    info.height = height;
}

struct Processor::Impl {
    struct FieldLuma {
        uint8_t preferred, previous_preferred, current, previous;
    };
    ComPtr<IWICImagingFactory> wic;
    std::deque<Field> history;
    std::vector<uint32_t> downscale_rows;
    std::vector<FieldLuma> extraction_rows;
    Rect crop_candidate, crop_locked;
    unsigned crop_count{}, crop_width{}, crop_height{};
    uint64_t crop_revision{};
    Clock::time_point crop_deadline{};
    bool crop_pending{};
    CropResult crop_result{};

    void reset_crop_candidate() {
        crop_candidate = {};
        crop_count = 0;
    }

    void expire_crop(Clock::time_point now) {
        if (crop_pending && now >= crop_deadline) {
            crop_pending = false;
            crop_result = CropResult::NoBorders;
        }
    }

    void crop(std::vector<std::shared_ptr<Frame>>& frames, const Crop& options) {
        if (frames.empty()) return;
        const auto& first = *frames.front();
        if (first.width != crop_width || first.height != crop_height) {
            crop_locked = {};
            reset_crop_candidate();
            crop_width = first.width;
            crop_height = first.height;
        }
        expire_crop(first.received);
        if (crop_pending) {
            // A paired sample must agree at both field times. Keep their outer edges.
            auto observed = detect_crop(first);
            for (size_t i = 1; observed.width && i < frames.size(); ++i) {
                const auto other = detect_crop(*frames[i]);
                observed = other.width && near_crop(observed, other) ? union_crop(observed, other) : Rect{};
            }
            if (!observed.width) crop_count = 0;
            else if (!crop_count || !near_crop(crop_candidate, observed)) {
                crop_candidate = observed;
                crop_count = 1;
            } else {
                crop_candidate = union_crop(crop_candidate, observed);
                if (++crop_count == 16) {
                    crop_pending = false;
                    if (crop_candidate.x == 0 && crop_candidate.y == 0 &&
                        crop_candidate.width == int(first.width) && crop_candidate.height == int(first.height)) {
                        crop_result = CropResult::NoBorders;
                    } else {
                        crop_locked = crop_candidate;
                        crop_result = CropResult::Detected;
                    }
                }
            }
        }
        const Rect base = crop_locked.width ? crop_locked : Rect{0, 0, int(first.width), int(first.height)};
        const auto rect = adjust_edges(base, options);
        for (auto& frame : frames) frame = crop_frame(frame, rect);
    }

    bool decode_jpeg(Frame& frame, const Sample& sample) {
        if (!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                            IID_PPV_ARGS(&wic)))) return false;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> jpeg;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(sample.data.data()), DWORD(sample.data.size()))) ||
            FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &jpeg)) ||
            FAILED(wic->CreateFormatConverter(&converter))) return false;
        UINT width{}, height{};
        if (FAILED(jpeg->GetSize(&width, &height)) || width != frame.width || height != frame.height ||
            FAILED(converter->Initialize(jpeg.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone,
                                         nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
        return SUCCEEDED(converter->CopyPixels(nullptr, width * 4, UINT(frame.pixels.size() * 4),
                                               reinterpret_cast<BYTE*>(frame.pixels.data())));
    }

    std::shared_ptr<Frame> normalize(const VideoFormat& format, const Sample& sample,
                                     const Processing& options, Clock::time_point received,
                                     unsigned height, bool compact_field) {
        if (!height || !format.width) return {};
        auto pitch = format.pitch;
        const size_t rows = format.pixel == Pixel::Nv12 ? size_t(height) + (height + 1) / 2 : height;
        if (compact_field && format.pixel != Pixel::Mjpeg && sample.data.size() < rows * pitch)
            pitch = format.pixel == Pixel::Nv12 ? format.width :
                    format.pixel == Pixel::Bgr24 ? (format.width * 3 + 3) & ~3u :
                    format.width * (format.pixel == Pixel::Bgr32 ? 4u : 2u);
        if (format.pixel != Pixel::Mjpeg && sample.data.size() < rows * pitch) return {};
        auto frame = make_frame(format.width, height, received, sample.start);
        if (format.pixel == Pixel::Mjpeg) return decode_jpeg(*frame, sample) ? frame : nullptr;
        const bool rgb_input = format.pixel == Pixel::Bgr24 || format.pixel == Pixel::Bgr32;
        const int range = options.range ? options.range : format.range;
        const int matrix = options.matrix ? options.matrix : format.matrix;
        const bool hd = matrix ? matrix == 709 : format.height > 576;
        const bool full = range ? range == 2 : rgb_input;
        for (unsigned y = 0; y < height; ++y) {
            auto line = sample.data.data() + size_t(pitch) * (format.bottom_up ? height - 1 - y : y);
            auto out = frame->pixels.data() + size_t(y) * format.width;
            if (rgb_input) {
                const unsigned step = format.pixel == Pixel::Bgr24 ? 3 : 4;
                auto expand = [full](int value) { return full ? value : ((value - 16) * 298 + 128) >> 8; };
                for (unsigned x = 0; x < format.width; ++x, line += step)
                    out[x] = rgb(expand(line[2]), expand(line[1]), expand(line[0]));
            } else if (format.pixel == Pixel::Nv12) {
                auto uv = sample.data.data() + size_t(pitch) * (height + y / 2);
                for (unsigned x = 0; x < format.width; x += 2) {
                    out[x] = yuv(line[x], uv[x], uv[x + 1], hd, full);
                    out[x + 1] = yuv(line[x + 1], uv[x], uv[x + 1], hd, full);
                }
            } else {
                const bool uyvy = format.pixel == Pixel::Uyvy;
                for (unsigned x = 0; x < format.width; x += 2, line += 4) {
                    const int u = line[uyvy ? 0 : 1], v = line[uyvy ? 2 : 3];
                    out[x] = yuv(line[uyvy ? 1 : 0], u, v, hd, full);
                    out[x + 1] = yuv(line[uyvy ? 3 : 2], u, v, hd, full);
                }
            }
        }
        return frame;
    }

    void lock_extracted_edges(Frame& output, const Frame& current, const Frame& preferred,
                              const Frame& previous, const Frame& previous_preferred) {
        constexpr int min_contrast = 32;
        constexpr int cache_size = 4;
        const int width = int(current.width), height = int(current.height);
        extraction_rows.resize(size_t(cache_size) * width);
        std::array<int, cache_size> cached;
        cached.fill(-1);
        const auto row_at = [&](int y) {
            const int slot = y % cache_size;
            auto* row = extraction_rows.data() + size_t(slot) * width;
            if (cached[slot] != y) {
                const auto offset = size_t(y) * width;
                for (int x = 0; x < width; ++x) {
                    const auto p = offset + x;
                    row[x] = {uint8_t(luma(preferred.pixels[p])), uint8_t(luma(previous_preferred.pixels[p])),
                              uint8_t(luma(current.pixels[p])), uint8_t(luma(previous.pixels[p]))};
                }
                cached[slot] = y;
            }
            return row;
        };
        const auto stable_end = [](const FieldLuma& reference, const FieldLuma& other) {
            constexpr int same_luma = 12;
            return std::abs(reference.preferred - reference.previous_preferred) <= same_luma &&
                std::abs(other.current - other.previous) <= same_luma &&
                std::abs(reference.preferred - other.current) <= same_luma &&
                std::abs(reference.previous_preferred - other.previous) <= same_luma;
        };
        for (int y = 1; y < height; ++y) {
            const auto* upper = row_at(y - 1);
            const auto* lower = row_at(y);
            const auto* above = y >= 2 ? row_at(y - 2) : nullptr;
            const auto* below = y + 1 < height ? row_at(y + 1) : nullptr;
            for (int x = 0; x < width; ++x) {
                const auto& a = upper[x];
                const auto& b = lower[x];
                const int contrast = b.preferred - a.preferred;
                if (std::abs(contrast) < min_contrast) continue;
                const int sign = contrast > 0 ? 1 : -1;
                if (sign * (b.previous_preferred - a.previous_preferred) < min_contrast) continue;
                const auto matches = [&](const FieldLuma& top, const FieldLuma& bottom) {
                    return sign * (bottom.current - top.current) >= min_contrast &&
                        sign * (bottom.previous - top.previous) >= min_contrast &&
                        (stable_end(a, top) || stable_end(b, bottom));
                };
                if (matches(a, b)) continue;
                int shift;
                if (above && matches(above[x], a)) shift = -1;
                else if (below && matches(b, below[x])) shift = 1;
                else continue;
                // Use the preferred field for both edge positions, including the
                // neighboring row where the other field could leave a displaced stroke.
                for (int row = y - 1 + std::min(shift, 0); row <= y + std::max(shift, 0); ++row) {
                    const auto p = size_t(row) * width + x;
                    output.pixels[p] = preferred.pixels[p];
                }
            }
        }
    }

    std::shared_ptr<Frame> reconstruct(Field field, const Processing& options, int preferred_parity,
                                       const Field* next_in_pair) {
        if (!history.empty() && history.front().parity == field.parity) history.clear();
        history.push_front(field);
        if (history.size() > 4) history.pop_back();
        auto& current = *field.frame;
        const bool extract = extraction(options);
        const bool weave = options.method == "weave";
        const auto compatible = [&](size_t i) {
            return history.size() > i && history[i].frame->width == current.width &&
                   history[i].frame->height == current.height;
        };
        const bool paired = compatible(1);
        const bool use_history = paired && compatible(2) && compatible(3);
        const auto stationary = [&](size_t pixel, size_t neighbor) {
            const auto& previous_same = history[2].frame->pixels;
            const auto& opposite = history[1].frame->pixels;
            const auto& previous_opposite = history[3].frame->pixels;
            return std::abs(luma(current.pixels[pixel]) - luma(previous_same[pixel])) +
                std::abs(luma(current.pixels[neighbor]) - luma(previous_same[neighbor])) +
                std::abs(luma(opposite[pixel]) - luma(previous_opposite[pixel])) < 28;
        };
        if (extract) {
            if (!options.reduce_flicker || !use_history || field.parity == preferred_parity)
                return field.frame;
            // Work on a separate frame so future motion checks use the original fields.
            auto result = make_frame(current.width, current.height, current.received, current.pts);
            const auto& opposite = history[1].frame->pixels;
            for (size_t pixel = 0; pixel < current.pixels.size(); ++pixel) {
                result->pixels[pixel] = stationary(pixel, pixel)
                    ? opposite[pixel] : current.pixels[pixel];
            }
            if (options.extraction_edge_lock)
                lock_extracted_edges(*result, current, *history[1].frame, *history[2].frame, *history[3].frame);
            return result;
        }
        if (weave && !paired) return {};
        const bool reduce_height = downscale(options);
        const bool yadif = options.method == "yadif2x" || reduce_height;
        const bool use_yadif = yadif && paired && compatible(2) && (next_in_pair || compatible(3));
        const bool use_static_weave = !yadif && use_history && (options.method == "mad" || options.reduce_flicker);
        const bool stabilize_downscale = reduce_height && options.downscale_reduce_flicker && use_history;
        const auto render_missing = [&](uint32_t* out, unsigned y) {
            const auto here = size_t(y / 2) * current.width;
            if (weave) {
                std::copy_n(history[1].frame->pixels.data() + here, current.width, out);
                return;
            }
            if (use_yadif) {
                // For the first field of a paired sample, the second field is already available.
                const auto& older = next_in_pair ? history[1] : history[3];
                const auto& newer = next_in_pair ? *next_in_pair : history[1];
                yadif_line(out, field, history[2], older, newer, int(y));
                if (stabilize_downscale) {
                    for (unsigned x = 0; x < current.width; ++x) {
                        if (stationary(here + x, here + x))
                            out[x] = newer.frame->pixels[here + x];
                    }
                }
                return;
            }
            const auto neighbor_row = (y & 1) ? std::min(y / 2 + 1, current.height - 1) :
                                       (y >= 2 ? y / 2 - 1 : 0);
            const auto neighbor = size_t(neighbor_row) * current.width;
            for (unsigned x = 0; x < current.width; ++x) {
                auto bob = average(current.pixels[here + x], current.pixels[neighbor + x]);
                if (use_static_weave && stationary(here + x, neighbor + x))
                    bob = history[1].frame->pixels[here + x];
                out[x] = bob;
            }
        };
        if (reduce_height) {
            const auto filter = options.downscale_filter;
            const bool nearest = filter == DownscaleFilter::Even || filter == DownscaleFilter::Odd;
            const int phase = filter == DownscaleFilter::Odd ? 1 : 0;
            if (nearest && phase == field.parity) return field.frame;
            auto output = make_frame(current.width, current.height, current.received, current.pts);
            if (nearest) {
                for (unsigned y = 0; y < output->height; ++y)
                    render_missing(output->pixels.data() + size_t(y) * output->width, 2 * y + phase);
                return output;
            }

            // Native rows are read in place. At most six interpolated rows are
            // live in the widest filter window. Reuse their storage across fields.
            constexpr int row_slots = int(spline36_weights.size() / 2);
            const int slots = filter == DownscaleFilter::Box ? 1 : row_slots;
            downscale_rows.resize(size_t(slots) * current.width);
            std::array<int, row_slots> cached_rows;
            cached_rows.fill(-1);
            const auto row_at = [&](int y) -> const uint32_t* {
                const int index = y / 2;
                if ((y & 1) == field.parity)
                    return current.pixels.data() + size_t(index) * current.width;
                const int slot = index % slots;
                auto* row = downscale_rows.data() + size_t(slot) * current.width;
                if (cached_rows[slot] != y) {
                    render_missing(row, y);
                    cached_rows[slot] = y;
                }
                return row;
            };
            switch (filter) {
            case DownscaleFilter::Bicubic: filter_half_height(*output, bicubic_weights, row_at); break;
            case DownscaleFilter::Lanczos2: filter_half_height(*output, lanczos2_weights, row_at); break;
            case DownscaleFilter::Spline36: filter_half_height(*output, spline36_weights, row_at); break;
            default:
                for (unsigned y = 0; y < output->height; ++y) {
                    const auto* even = row_at(2 * y);
                    const auto* odd = row_at(2 * y + 1);
                    auto* out = output->pixels.data() + size_t(y) * output->width;
                    for (unsigned x = 0; x < output->width; ++x)
                        out[x] = average(even[x], odd[x]);
                }
                break;
            }
            return output;
        }
        auto result = make_frame(current.width, current.height * 2, current.received, current.pts);
        for (unsigned y = 0; y < result->height; ++y) {
            auto* out = result->pixels.data() + size_t(y) * current.width;
            if (int(y & 1) == field.parity)
                std::copy_n(current.pixels.data() + size_t(y / 2) * current.width, current.width, out);
            else
                render_missing(out, y);
        }
        if (weave) history.clear();
        return result;
    }
};

Processor::Processor() : impl_(std::make_unique<Impl>()) {}
Processor::~Processor() = default;
void Processor::reset(bool reset_viewport) {
    impl_->history.clear();
    impl_->reset_crop_candidate();
    if (reset_viewport) {
        impl_->crop_locked = {};
        impl_->crop_pending = false;
        impl_->crop_result = CropResult::None;
    }
}

void Processor::configure_crop(const Crop& options, Clock::time_point now) {
    if (options.revision == impl_->crop_revision) return;
    impl_->crop_revision = options.revision;
    impl_->reset_crop_candidate();
    impl_->crop_result = CropResult::None;
    impl_->crop_pending = options.action == CropAction::Detect;
    impl_->crop_deadline = now + std::chrono::seconds(4);
    if (options.action == CropAction::Clear || options.action == CropAction::Reset) {
        impl_->crop_locked = {};
        impl_->crop_result = options.action == CropAction::Reset ? CropResult::Reset : CropResult::Cleared;
    }
}

CropResult Processor::take_crop_result(Clock::time_point now) {
    impl_->expire_crop(now);
    return std::exchange(impl_->crop_result, CropResult::None);
}

std::vector<std::shared_ptr<Frame>> Processor::video(const VideoFormat& format, const Sample& sample,
    const Processing& options, Clock::time_point received, bool& single_field, bool& half_height,
    const std::function<void(const std::shared_ptr<Frame>&)>& first_ready) {
    auto processing = options;
    if (processing.scan == "auto" && sample.parity >= 0) processing.scan = "interlaced";
    const bool use_fields = interlaced(format, processing);
    single_field = use_fields && (format.one_field || sample.parity >= 0);
    const auto rows = format.pixel == Pixel::Nv12 ? size_t(format.height) * 3 / 2 : format.height;
    const bool short_buffer = single_field && format.height > 1 && format.pixel != Pixel::Mjpeg &&
        sample.data.size() < size_t(format.pitch) * rows;
    half_height = single_field && format.one_field && format.height <= 320 && !short_buffer;
    const auto full = impl_->normalize(format, sample, processing, received,
                                       short_buffer ? format.height / 2 : format.height,
                                       half_height || short_buffer);
    if (!full || (use_fields && !half_height && !short_buffer && full->height < 2)) return {};
    if (sample.discontinuity) reset();
    if (!use_fields) {
        std::vector<std::shared_ptr<Frame>> frames{full};
        impl_->crop(frames, options.crop);
        return frames;
    }
    const int preferred_parity = processing.order == "bff" ? 1 : processing.order == "tff" ? 0 :
        sample.first_parity >= 0 ? sample.first_parity : std::max(format.first_parity, 0);
    int first = preferred_parity;
    if (single_field) first = sample.parity >= 0 ? sample.parity :
        impl_->history.empty() ? first : 1 - impl_->history.front().parity;
    const double half_period = 0.5 / (format.fps > 0 ? format.fps : 60.0);
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(half_period));
    std::vector<std::shared_ptr<Frame>> frames;
    std::array<Field, 2> fields;
    const int field_count = single_field ? 1 : 2;
    for (int i = 0; i < field_count; ++i) {
        int parity = first ^ i;
        auto field = full;
        if (!half_height && !short_buffer) {
            field = make_frame(full->width, full->height / 2, received, sample.start);
            for (unsigned y = 0; y < field->height; ++y)
                std::copy_n(full->pixels.data() + size_t(y * 2 + parity) * full->width,
                            full->width, field->pixels.data() + size_t(y) * field->width);
        }
        if (i && field->pts >= 0) field->pts += int64_t(half_period * 10000000.0);
        fields[i] = {std::move(field), parity};
    }
    const auto& crop = options.crop;
    // Weave can skip the first field, and auto crop compares both outputs.
    const bool publish_early = first_ready && field_count == 2 &&
        (extraction(processing) || processing.method != "weave") &&
        !impl_->crop_pending && !impl_->crop_locked.width &&
        !crop.top && !crop.left && !crop.right && !crop.bottom;
    for (int i = 0; i < field_count; ++i) {
        auto output = impl_->reconstruct(fields[i], processing, preferred_parity,
                                         !i && field_count == 2 ? &fields[1] : nullptr);
        if (!output) continue;
        if (i && !extraction(processing) && processing.method == "weave")
            output->pts = sample.start;
        else output->due += period * i;
        if (publish_early && i == 0) first_ready(output);
        frames.push_back(std::move(output));
    }
    impl_->crop(frames, options.crop);
    return frames;
}

std::vector<int16_t> audio_pcm(const AudioFormat& format, const Sample& sample) {
    if (!format.align || !format.channels) return {};
    const auto count = sample.data.size() / format.align;
    std::vector<int16_t> out(count * 2);
    const auto read = [&](const uint8_t* bytes) -> int16_t {
        if (format.floating) {
            float value;
            memcpy(&value, bytes, sizeof(value));
            if (!std::isfinite(value)) return 0;
            return int16_t(std::clamp(value * 32768.0f, -32768.0f, 32767.0f));
        }
        if (format.bits == 8) return int16_t((int(bytes[0]) - 128) * 256);
        // WAVEFORMATEXTENSIBLE stores valid bits at the high end of the container.
        const unsigned index = format.bits / 8 - 2;
        return int16_t(unsigned(bytes[index]) | (unsigned(bytes[index + 1]) << 8));
    };
    for (size_t i = 0; i < count; ++i) {
        const auto* source = sample.data.data() + i * format.align;
        out[i * 2] = read(source);
        out[i * 2 + 1] = format.channels == 1 ? out[i * 2] : read(source + format.bits / 8);
    }
    return out;
}
} // namespace capture
