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
#include <type_traits>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace capture {
namespace {
bool extraction(const Processing& options) { return options.scan == "extract"; }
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

struct ScaleLayout {
    int width{}, height{}, active_width{}, active_height{};
    int left{}, top{}, source_width{}, source_height{};
};

ScaleLayout scale_layout(int width, int height, const Scale& scale) {
    const auto extent = [](int source, int target) {
        return target < 0 ? std::max(1, source / 2) : target ? std::min(source, target) : source;
    };
    const int w = extent(width, scale.width), h = extent(height, scale.height);
    ScaleLayout layout{w, h, w, h, 0, 0, width, height};
    if (!scale.width || !scale.height || (w == width && h == height)) return layout;
    const double ratio = double(width) / height;
    if (scale.fit == ScaleFit::Pad) {
        layout.active_width = std::clamp(int(std::lround(h * ratio)), 1, w);
        layout.active_height = std::clamp(int(std::lround(w / ratio)), 1, h);
        layout.left = (w - layout.active_width) / 2;
        layout.top = (h - layout.active_height) / 2;
    } else if (scale.fit == ScaleFit::Crop) {
        layout.source_width = std::clamp(int(std::lround(height * (double(w) / h))), w, width);
        layout.source_height = std::clamp(int(std::lround(width * (double(h) / w))), h, height);
        layout.left = (width - layout.source_width) / 2;
        layout.top = (height - layout.source_height) / 2;
    }
    return layout;
}

double scale_kernel(DownscaleFilter filter, double x) {
    x = std::abs(x);
    if (filter == DownscaleFilter::Bicubic) {
        if (x < 1) return (1.5 * x - 2.5) * x * x + 1;
        return x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0;
    }
    if (filter == DownscaleFilter::Lanczos2) {
        const auto sinc = [](double n) {
            const double angle = n * 3.14159265358979323846;
            return n == 0 ? 1.0 : std::sin(angle) / angle;
        };
        return x < 2 ? sinc(x) * sinc(x / 2) : 0;
    }
    if (x < 1) return ((13.0 / 11 * x - 453.0 / 209) * x - 3.0 / 209) * x + 1;
    if (x < 2) {
        x -= 1;
        return ((-6.0 / 11 * x + 270.0 / 209) * x - 156.0 / 209) * x;
    }
    if (x < 3) {
        x -= 2;
        return ((1.0 / 11 * x - 45.0 / 209) * x + 26.0 / 209) * x;
    }
    return 0;
}

struct ScaleTap { int index, weight; };
struct ScaleAxis {
    int source{}, target{};
    DownscaleFilter filter{};
    std::vector<std::vector<ScaleTap>> coefficients;

    void prepare(int input, int output, DownscaleFilter selected) {
        if (source == input && target == output && filter == selected) return;
        source = input;
        target = output;
        filter = selected;
        coefficients.clear();
        if (input == output) return;
        coefficients.resize(output);
        const double ratio = double(input) / output;
        for (int i = 0; i < output; ++i) {
            auto& taps = coefficients[i];
            const double center = (i + 0.5) * ratio - 0.5;
            if (selected == DownscaleFilter::Even || selected == DownscaleFilter::Odd) {
                const int phase = ratio == 2 && selected == DownscaleFilter::Even ? 0 : 1;
                taps.push_back({ratio == 2 ? 2 * i + phase :
                                std::clamp(int(std::lround(center)), 0, input - 1), 4096});
                continue;
            }
            const bool box = selected == DownscaleFilter::Box;
            const double origo = i * ratio, end = (i + 1) * ratio;
            const double support = (selected == DownscaleFilter::Spline36 ? 3 : 2) * ratio;
            const int first = int(std::floor(box ? origo : center - support));
            const int last = int(std::ceil(box ? end : center + support));
            const auto weight = [&](int j) {
                return box ? std::max(0.0, std::min(end, j + 1.0) - std::max(origo, double(j))) :
                             scale_kernel(selected, (j - center) / ratio);
            };
            double total = 0;
            for (int j = first; j < last; ++j) total += weight(j);
            // Round the cumulative sum to keep the DC gain exactly one, even
            // when a very large reduction uses hundreds of taps.
            double sum = 0;
            int rounded = 0;
            for (int j = first; j < last; ++j) {
                sum += weight(j);
                const int next = int(std::lround(4096 * sum / total));
                if (next != rounded) {
                    const int index = std::clamp(j, 0, input - 1);
                    if (!taps.empty() && taps.back().index == index) taps.back().weight += next - rounded;
                    else taps.push_back({index, next - rounded});
                }
                rounded = next;
            }
        }
    }
};

uint32_t scale_pixel(const uint32_t* input, size_t stride, const std::vector<ScaleTap>& taps) {
    const auto zero = _mm_setzero_si128();
    auto sum = _mm_set1_epi32(2048);
    for (const auto& tap : taps) {
        const auto value = _mm_cvtsi32_si128(int(input[tap.index * stride]));
        const auto expanded = _mm_unpacklo_epi16(_mm_unpacklo_epi8(value, zero), zero);
        sum = _mm_add_epi32(sum, _mm_madd_epi16(expanded, _mm_set1_epi32(uint16_t(tap.weight))));
    }
    const auto scaled = _mm_packs_epi32(_mm_srai_epi32(sum, 12), zero);
    return uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(scaled, zero)));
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
        if (extraction(options)) {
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

void apply_scale_size(OutputInfo& info, const Processing& options, const std::string& dar) {
    if (!options.scale.width && !options.scale.height) return;
    const auto l = scale_layout(int(info.width), int(info.height), options.scale);
    if (dar == "par") info.dar = float(l.width) / l.height;
    else if (dar == "auto") {
        info.dar *= (float(l.width) / l.height) / (float(l.active_width) / l.active_height);
        info.dar *= (float(l.source_width) / l.source_height) / (float(info.width) / info.height);
    }
    info.width = unsigned(l.width);
    info.height = unsigned(l.height);
    if (options.scale.before_crop) {
        info.max_width = info.width + 2 * crop_limit;
        info.max_height = info.height + 2 * crop_limit;
    }
}

struct Processor::Impl {
    struct FieldLuma {
        uint8_t preferred, previous_preferred, current, previous;
    };
    ComPtr<IWICImagingFactory> wic;
    std::deque<Field> history;
    bool weave_pending{};
    std::vector<uint32_t> downscale_rows;
    ScaleAxis horizontal, vertical;
    std::vector<uint32_t> scaled_rows;

    std::shared_ptr<Frame> scale_frame(const std::shared_ptr<Frame>& input, const Scale& scale) {
        if (!scale.width && !scale.height) return input;
        const auto l = scale_layout(int(input->width), int(input->height), scale);
        if (unsigned(l.width) == input->width && unsigned(l.height) == input->height) return input;
        auto output = make_frame(l.width, l.height, input->received, input->pts);
        output->due = input->due;
        output->before_scale_width = input->width;
        output->before_scale_height = input->height;
        const bool crop = scale.fit == ScaleFit::Crop;
        const auto* source = input->pixels.data() + (crop ? size_t(l.top) * input->width + l.left : 0);
        auto* dest = output->pixels.data() + (crop ? 0 : size_t(l.top) * l.width + l.left);
        const auto row_at = [&](int y) { return source + size_t(y) * input->width; };
        if (l.width == l.source_width && l.height == l.active_height &&
            l.width == l.active_width && l.source_height == 2 * l.height) {
            switch (scale.filter) {
            case DownscaleFilter::Bicubic: filter_half_height(*output, bicubic_weights, row_at); return output;
            case DownscaleFilter::Lanczos2: filter_half_height(*output, lanczos2_weights, row_at); return output;
            case DownscaleFilter::Spline36: filter_half_height(*output, spline36_weights, row_at); return output;
            default: break;
            }
        }
        horizontal.prepare(l.source_width, l.active_width, scale.filter);
        vertical.prepare(l.source_height, l.active_height, scale.filter);
        size_t stride = input->width;
        if (!horizontal.coefficients.empty()) {
            const bool two_pass = !vertical.coefficients.empty();
            if (two_pass) scaled_rows.resize(size_t(l.active_width) * l.source_height);
            for (int y = 0; y < l.source_height; ++y) {
                const auto* in = row_at(y);
                auto* out = two_pass ? scaled_rows.data() + size_t(y) * l.active_width :
                                       dest + size_t(y) * l.width;
                for (int x = 0; x < l.active_width; ++x)
                    out[x] = scale_pixel(in, 1, horizontal.coefficients[x]);
            }
            if (!two_pass) return output;
            source = scaled_rows.data();
            stride = l.active_width;
        }
        for (int y = 0; y < l.active_height; ++y) {
            auto* out = dest + size_t(y) * l.width;
            if (vertical.coefficients.empty())
                std::copy_n(source + size_t(y) * stride, l.active_width, out);
            else
                for (int x = 0; x < l.active_width; ++x)
                    out[x] = scale_pixel(source + x, stride, vertical.coefficients[y]);
        }
        return output;
    }
    std::vector<FieldLuma> extraction_rows;
    Rect crop_candidate, crop_locked;
    unsigned crop_count{};
    CropGeometry crop_geometry;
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

    void prepare_crop(const Frame& first, int scan, int parity) {
        const CropGeometry geometry{first.width, first.height, scan, parity};
        if (!(geometry == crop_geometry)) {
            crop_locked = {};
            reset_crop_candidate();
            crop_geometry = geometry;
        }
        expire_crop(first.received);
    }

    Rect crop_rect(const Frame& first, const Crop& options) const {
        const Rect base = crop_locked.width ? crop_locked : Rect{0, 0, int(first.width), int(first.height)};
        return adjust_edges(base, options);
    }

    void crop(std::vector<std::shared_ptr<Frame>>& frames, const Crop& options, int scan, int parity) {
        if (frames.empty()) return;
        const auto& first = *frames.front();
        prepare_crop(first, scan, parity);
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
        const auto rect = crop_rect(first, options);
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
        const auto& color = options.color;
        const int black = (full ? 0 : 16) + color.black;
        const int white = (full ? 255 : 235) + color.white - 255;
        const int span = std::max(1, white - black);
        const bool levels = color.black || color.white != 255;
        const bool tint = color.hue || color.saturation != 100;
        const double angle = color.hue * (3.14159265358979323846 / 180);
        const int cosine = tint ? int(std::lround(std::cos(angle) * color.saturation * 256 / 100)) : 256;
        const int sine = tint ? int(std::lround(std::sin(angle) * color.saturation * 256 / 100)) : 0;
        const auto adjust_luma = [&](int value) {
            if (!levels) return value;
            return (full ? 0 : 16) + ((value - black) * (full ? 255 : 219) + span / 2) / span;
        };
        const auto row_at = [&](unsigned y) {
            return sample.data.data() + size_t(pitch) * (format.bottom_up ? height - 1 - y : y);
        };
        if (rgb_input) {
            for (unsigned y = 0; y < height; ++y) {
                auto line = row_at(y);
                auto out = frame->pixels.data() + size_t(y) * format.width;
                const unsigned step = format.pixel == Pixel::Bgr24 ? 3 : 4;
                auto expand = [full](int value) { return full ? value : ((value - 16) * 298 + 128) >> 8; };
                for (unsigned x = 0; x < format.width; ++x, line += step)
                    out[x] = rgb(expand(line[2]), expand(line[1]), expand(line[0]));
            }
            return frame;
        }
        const auto convert_yuv = [&](auto correct) {
            const auto convert_pair = [&](uint32_t* out, int first, int second, int u, int v) {
                if constexpr (decltype(correct)::value) {
                    if (tint) {
                        u -= 128;
                        v -= 128;
                        const int rotated = (cosine * u - sine * v + 128) >> 8;
                        v = 128 + ((sine * u + cosine * v + 128) >> 8);
                        u = 128 + rotated;
                    }
                    first = adjust_luma(first);
                    second = adjust_luma(second);
                }
                out[0] = yuv(first, u, v, hd, full);
                out[1] = yuv(second, u, v, hd, full);
            };
            const bool uyvy = format.pixel == Pixel::Uyvy;
            const int u_index = uyvy ? 0 : 1, v_index = uyvy ? 2 : 3;
            for (unsigned y = 0; y < height; ++y) {
                const auto* line = row_at(y);
                auto* out = frame->pixels.data() + size_t(y) * format.width;
                if (format.pixel == Pixel::Nv12) {
                    const auto* uv = sample.data.data() + size_t(pitch) * (height + y / 2);
                    for (unsigned x = 0; x < format.width; x += 2)
                        convert_pair(out + x, line[x], line[x + 1], uv[x], uv[x + 1]);
                } else {
                    for (unsigned x = 0; x < format.width; x += 2) {
                        const auto* packed = line + size_t(x) * 2;
                        int u = packed[u_index], v = packed[v_index];
                        if constexpr (decltype(correct)::value) {
                            if (color.chroma_half_px) {
                                // Positive shifts color right by reading earlier 4:2:2 samples.
                                const int position = std::clamp(int(x) * 2 - color.chroma_half_px,
                                                                0, int(format.width - 2) * 2);
                                const auto* a = line + (position & ~3);
                                const int fraction = position & 3;
                                const auto* b = fraction ? a + 4 : a;
                                u = ((4 - fraction) * a[u_index] + fraction * b[u_index] + 2) / 4;
                                v = ((4 - fraction) * a[v_index] + fraction * b[v_index] + 2) / 4;
                            }
                        }
                        convert_pair(out + x, packed[uyvy ? 1 : 0], packed[uyvy ? 3 : 2], u, v);
                    }
                }
            }
        };
        if (levels || tint || (format.pixel != Pixel::Nv12 && color.chroma_half_px))
            convert_yuv(std::true_type{});
        else
            convert_yuv(std::false_type{});
        return frame;
    }

    void lock_field_edges(Frame& output, const Frame& current, const Frame& preferred,
                          const Frame& previous, const Frame& previous_preferred,
                          int output_parity = -1, bool blend = false) {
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
                    const auto input = size_t(row) * width + x;
                    const auto dest = output_parity < 0 ? input : size_t(2 * row + output_parity) * width + x;
                    output.pixels[dest] = blend ? average(current.pixels[input], preferred.pixels[input]) :
                                                  preferred.pixels[input];
                }
            }
        }
    }

    std::shared_ptr<Frame> reconstruct(Field field, const Processing& options, int preferred_parity,
                                       const Field* next_in_pair) {
        if (!history.empty() && history.front().parity == field.parity) {
            history.clear();
            weave_pending = false;
        }
        history.push_front(field);
        if (history.size() > 4) history.pop_back();
        auto& current = *field.frame;
        const bool extract = extraction(options);
        const bool weave = options.method == "weave";
        const bool yadif = options.method == "yadif2x";
        auto flicker = options.flicker;
        if (flicker == FlickerReduction::Default)
            flicker = extract || options.method == "bob" ? FlickerReduction::Adaptive : FlickerReduction::Off;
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
            if (flicker == FlickerReduction::Off || !use_history || field.parity == preferred_parity)
                return field.frame;
            // Work on a separate frame so future motion checks use the original fields.
            auto result = make_frame(current.width, current.height, current.received, current.pts);
            const auto& opposite = history[1].frame->pixels;
            for (size_t pixel = 0; pixel < current.pixels.size(); ++pixel) {
                result->pixels[pixel] = stationary(pixel, pixel)
                    ? opposite[pixel] : current.pixels[pixel];
            }
            if (flicker == FlickerReduction::EdgeLock)
                lock_field_edges(*result, current, *history[1].frame, *history[2].frame, *history[3].frame);
            return result;
        }
        if (weave) {
            if (!weave_pending || !paired) {
                weave_pending = true;
                return {};
            }
            weave_pending = false;
        }
        const bool use_yadif = yadif && paired && compatible(2) && (next_in_pair || compatible(3));
        const bool adaptive = flicker == FlickerReduction::Adaptive && use_history;
        const bool lock_edges = flicker == FlickerReduction::EdgeLock && use_history;
        const bool use_static_weave = !yadif && use_history && (options.method == "mad" || adaptive);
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
                if (adaptive) {
                    for (unsigned x = 0; x < current.width; ++x) {
                        const auto pixel = here + x;
                        if (stationary(pixel, pixel) &&
                            std::abs(luma(newer.frame->pixels[pixel]) - luma(older.frame->pixels[pixel])) < 16)
                            out[x] = newer.frame->pixels[here + x];
                    }
                }
            } else {
                const auto neighbor_row = (y & 1) ? std::min(y / 2 + 1, current.height - 1) :
                                           (y >= 2 ? y / 2 - 1 : 0);
                const auto neighbor = size_t(neighbor_row) * current.width;
                for (unsigned x = 0; x < current.width; ++x) {
                    const auto bob = average(current.pixels[here + x], current.pixels[neighbor + x]);
                    const auto pixel = here + x;
                    // Adaptive can keep a stable pixel even when motion
                    // reaches the adjacent line used for interpolation.
                    const bool static_pixel = use_static_weave &&
                        (stationary(pixel, neighbor + x) ||
                         (adaptive && stationary(pixel, pixel)));
                    out[x] = static_pixel ? history[1].frame->pixels[pixel] : bob;
                }
            }
            if (lock_edges) {
                const auto& older = next_in_pair ? history[1] : history[3];
                const auto& newer = next_in_pair ? *next_in_pair : history[1];
                const int upper_row = int(y / 2) - (field.parity ? 1 : 0);
                if (upper_row < 0 || unsigned(upper_row + 1) >= current.height) return;
                const size_t upper = size_t(upper_row) * current.width;
                const size_t lower = upper + current.width;
                const auto still = [](uint32_t a, uint32_t b) {
                    return std::abs(int(a & 255) - int(b & 255)) <= 8 &&
                        std::abs(int((a >> 8) & 255) - int((b >> 8) & 255)) <= 8 &&
                        std::abs(int((a >> 16) & 255) - int((b >> 16) & 255)) <= 8;
                };
                for (unsigned x = 0; x < current.width; ++x) {
                    const auto a = current.pixels[upper + x], b = current.pixels[lower + x];
                    if (std::abs(luma(a) - luma(b)) < 32) continue;
                    const auto captured = newer.frame->pixels[here + x];
                    if ((still(captured, a) || still(captured, b)) &&
                        still(a, history[2].frame->pixels[upper + x]) &&
                        still(b, history[2].frame->pixels[lower + x]) &&
                        still(captured, older.frame->pixels[here + x]) &&
                        still(captured, history[3].frame->pixels[here + x]))
                        out[x] = captured;
                }
            }
        };
        // The independent scaler can read reconstructed rows directly for a
        // vertical half-size pass when no earlier crop or Weave post-pass is needed.
        const bool fused_half = !weave && options.scale.before_crop && !options.scale.width &&
            (options.scale.height == -1 || options.scale.height == int(current.height));
        if (fused_half) {
            const auto filter = options.scale.filter;
            const bool nearest = filter == DownscaleFilter::Even || filter == DownscaleFilter::Odd;
            const int phase = filter == DownscaleFilter::Odd ? 1 : 0;
            auto output = make_frame(current.width, current.height, current.received, current.pts);
            output->before_scale_width = current.width;
            output->before_scale_height = current.height * 2;
            if (nearest) {
                for (unsigned y = 0; y < output->height; ++y) {
                    auto* row = output->pixels.data() + size_t(y) * output->width;
                    if (phase == field.parity)
                        std::copy_n(current.pixels.data() + size_t(y) * output->width, output->width, row);
                    else render_missing(row, 2 * y + phase);
                }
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
        if (weave && (adaptive || lock_edges)) {
            // Weave already contains both captured parities. Adjust the
            // displaced edge on the nonpreferred parity of the woven image.
            const size_t other = field.parity == preferred_parity ? 1 : 0;
            const size_t preferred = 1 - other;
            lock_field_edges(*result, *history[other].frame, *history[preferred].frame,
                *history[other + 2].frame, *history[preferred + 2].frame, 1 - preferred_parity, adaptive);
        }
        if (weave && flicker == FlickerReduction::Off) history.clear();
        return result;
    }
};

Processor::Processor() : impl_(std::make_unique<Impl>()) {}
Processor::~Processor() = default;
void Processor::reset(bool reset_viewport) {
    impl_->history.clear();
    impl_->weave_pending = false;
    impl_->reset_crop_candidate();
    if (reset_viewport) {
        impl_->crop_geometry = {};
        impl_->crop_locked = {};
        impl_->crop_pending = false;
        impl_->crop_result = CropResult::None;
    }
}

void Processor::configure_crop(const Crop& options, Clock::time_point now) {
    if (options.revision == impl_->crop_revision) return;
    impl_->crop_revision = options.revision;
    if (options.action == CropAction::Save || options.action == CropAction::Restore) return;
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

bool CropViewport::valid(const CropGeometry& geometry) const {
    const auto width = int64_t(geometry.width) - left - right;
    const auto height = int64_t(geometry.height) - top - bottom;
    return std::min({left, top, right, bottom}) >= 0 &&
        std::max({left, top, right, bottom}) <= crop_limit &&
        (left || top || right || bottom) && width > 0 && height > 0 &&
        width >= geometry.width / 4 && height >= geometry.height / 4;
}

CropGeometry Processor::crop_geometry() const { return impl_->crop_geometry; }

std::optional<CropViewport> Processor::locked_crop() const {
    const auto& rect = impl_->crop_locked;
    const auto& geometry = impl_->crop_geometry;
    if (!rect.width || impl_->crop_pending) return std::nullopt;
    return CropViewport{rect.x, rect.y, int(geometry.width) - rect.x - rect.width,
                        int(geometry.height) - rect.y - rect.height};
}

bool Processor::restore_crop(const CropViewport& viewport) {
    const auto& geometry = impl_->crop_geometry;
    if (!viewport.valid(geometry)) return false;
    impl_->crop_locked = {viewport.left, viewport.top, int(geometry.width) - viewport.left - viewport.right,
                         int(geometry.height) - viewport.top - viewport.bottom};
    impl_->reset_crop_candidate();
    impl_->crop_pending = false;
    return true;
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
        std::vector<std::shared_ptr<Frame>> frames{
            options.scale.before_crop ? impl_->scale_frame(full, options.scale) : full};
        impl_->crop(frames, options.crop, 0, -1);
        if (!options.scale.before_crop) frames[0] = impl_->scale_frame(frames[0], options.scale);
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
    const int crop_scan = single_field ? 2 : 1;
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
    // Weave can skip the first field, and auto crop compares both outputs.
    const bool publish_early = first_ready && field_count == 2 &&
        (extraction(processing) || processing.method != "weave") &&
        !impl_->crop_pending;
    Rect early_crop{};
    for (int i = 0; i < field_count; ++i) {
        auto output = impl_->reconstruct(fields[i], processing, preferred_parity,
                                         !i && field_count == 2 ? &fields[1] : nullptr);
        if (!output) continue;
        if (options.scale.before_crop && !output->before_scale_height)
            output = impl_->scale_frame(output, options.scale);
        if (i && !extraction(processing) && processing.method == "weave")
            output->pts = sample.start;
        else output->due += period * i;
        if (publish_early) {
            if (i == 0) {
                impl_->prepare_crop(*output, crop_scan, preferred_parity);
                early_crop = impl_->crop_rect(*output, options.crop);
            }
            output = crop_frame(output, early_crop);
            if (!options.scale.before_crop)
                output = impl_->scale_frame(output, options.scale);
            if (i == 0) first_ready(output);
        }
        frames.push_back(std::move(output));
    }
    if (!publish_early) {
        impl_->crop(frames, options.crop, crop_scan, preferred_parity);
        if (!options.scale.before_crop)
            for (auto& frame : frames) frame = impl_->scale_frame(frame, options.scale);
    }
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
