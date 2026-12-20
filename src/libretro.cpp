#include "session.hpp"
#include "libretro.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <string_view>
#include <windows.h>

namespace {
using namespace capture;

retro_environment_t environment{};
retro_video_refresh_t video{};
retro_audio_sample_t audio_sample{};
retro_audio_sample_batch_t audio_batch{};
retro_input_poll_t input_poll{};
retro_log_printf_t log_printf{};
std::unique_ptr<Session> session;
Settings settings;
Catalog catalog;
Catalog startup_catalog;
std::optional<Pixel> active_pixel;
retro_system_av_info av{};
std::vector<uint32_t> black;
std::vector<int16_t> pcm;
double fraction{};
bool reinitialize_value{};
std::string last_status;
std::string last_auto_crop_option{"idle"}, last_reset_crop_option{"idle"};
Clock::time_point next_diagnostics{};
std::string page_value{"1"};

constexpr const char* timing_names[] = {"sink", "copy", "queue", "dispatch", "process", "publish",
    "hold", "poll", "handoff", "total", "due_error", "single", "first", "second", "interval",
    "within_pair", "between_pairs", "pcm_depth"};
enum TimingMetric { Sink, Copy, Queue, Dispatch, Process, Publish, Hold, Poll, Handoff,
    Total, DueError, Single, First, Second, Interval, WithinPair, BetweenPairs, PcmDepth };
std::array<TimingBucket, std::size(timing_names)> timing_buckets;
uint64_t timing_generation{}, first_sample_id{}, last_sample_id{}, prior_sample_id{};
Clock::time_point last_handoff{};
FieldSlot prior_field{};

void set_diagnostics(bool enabled) {
    timing_generation = session->set_diagnostics(enabled);
    for (auto& bucket : timing_buckets) bucket.clear();
    next_diagnostics = {};
    last_handoff = {};
    first_sample_id = last_sample_id = 0;
}

void record_video_timing(const OutputTiming& t, Clock::time_point handoff) {
    const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    const auto hold_until = std::clamp(t.due, t.published, t.picked);
    const auto total = ms(handoff - t.entry);
    timing_buckets[Sink].add(ms((t.copy_begin - t.entry) + (t.queued - t.copy_end)));
    timing_buckets[Copy].add(ms(t.copy_end - t.copy_begin));
    timing_buckets[Queue].add(ms(t.dequeued - t.queued));
    timing_buckets[Dispatch].add(ms(t.begin - t.dequeued));
    timing_buckets[Process].add(ms(t.finish - t.begin));
    timing_buckets[Publish].add(ms(t.published - t.finish));
    timing_buckets[Hold].add(ms(hold_until - t.published));
    timing_buckets[Poll].add(ms(t.picked - hold_until));
    timing_buckets[Handoff].add(ms(handoff - t.picked));
    timing_buckets[Total].add(total);
    timing_buckets[t.field == FieldSlot::Single ? Single : t.field == FieldSlot::First ? First : Second].add(total);
    timing_buckets[DueError].add(ms(handoff - t.due));
    if (last_handoff != Clock::time_point{}) {
        const auto interval = ms(handoff - last_handoff);
        timing_buckets[Interval].add(interval);
        if (prior_field == FieldSlot::First && t.field == FieldSlot::Second && prior_sample_id == t.sample_id)
            timing_buckets[WithinPair].add(interval);
        if (prior_field == FieldSlot::Second && t.field == FieldSlot::First && prior_sample_id != t.sample_id)
            timing_buckets[BetweenPairs].add(interval);
    }
    last_handoff = handoff;
    prior_field = t.field;
    prior_sample_id = t.sample_id;
    if (!first_sample_id) first_sample_id = t.sample_id;
    last_sample_id = t.sample_id;
}

retro_core_option_v2_category categories[] = {
    {"video", "Video Capture", "DirectShow video device, input and negotiated format."},
    {"processing", "Video Processing", "Scan mode, field processing, colors and display aspect ratio."},
    {"scaling", "Output Scaling", "Independent reduction applied after crop."},
    {"color", "Software Color", "YUV correction before RGB conversion."},
    {"crop", "Crop", "Set the output viewport within the captured image."},
    {"audio", "Audio Capture", "Audio input, PCM format and synchronization."},
    {"capture", "Capture Control", "Graph control and diagnostics."},
    {}
};
constexpr const char* prefix = "[DirectShow] ";
constexpr struct CropEdgeOption {
    const char* key;
    const char* fine_key;
    const char* label;
    const char* fine_label;
    int Crop::* value;
} crop_edges[] = {
    {"dshow_crop_top", "dshow_crop_top_fine", "Top", "Top Fine", &Crop::top},
    {"dshow_crop_left", "dshow_crop_left_fine", "Left", "Left Fine", &Crop::left},
    {"dshow_crop_right", "dshow_crop_right_fine", "Right", "Right Fine", &Crop::right},
    {"dshow_crop_bottom", "dshow_crop_bottom_fine", "Bottom", "Bottom Fine", &Crop::bottom},
};
constexpr struct DownscaleOption {
    const char* key;
    const char* label;
    DownscaleFilter filter;
} downscale_filters[] = {
    {"even", "Nearest Neighbor (Even)", DownscaleFilter::Even},
    {"odd", "Nearest Neighbor (Odd)", DownscaleFilter::Odd},
    {"box", "Box Average", DownscaleFilter::Box},
    {"bicubic", "Bicubic", DownscaleFilter::Bicubic},
    {"lanczos2", "Lanczos2", DownscaleFilter::Lanczos2},
    {"spline36", "Spline36", DownscaleFilter::Spline36},
};

constexpr std::vector<Choice> Catalog::* choice_lists[] = {
    &Catalog::video_devices, &Catalog::audio_devices, &Catalog::video_inputs,
    &Catalog::standards, &Catalog::video_formats, &Catalog::audio_inputs, &Catalog::audio_formats
};

std::filesystem::path system_path() {
    const char* directory = nullptr;
    if (!environment || !environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &directory) ||
        !directory || !*directory) return {};
    return std::filesystem::u8path(directory);
}

std::filesystem::path catalog_path() {
    const auto directory = system_path();
    return directory.empty() ? std::filesystem::path{} : directory / "directshow-capture-options-v1.txt";
}

void load_catalog() {
    const auto path = catalog_path();
    startup_catalog = {};
    if (path.empty()) return;
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    if (error || bytes > 2 * 1024 * 1024) return;
    std::ifstream stream(path);
    Catalog saved;
    for (auto list : choice_lists) {
        size_t count{};
        if (!(stream >> count) || count > 4096) return;
        auto& values = saved.*list;
        for (size_t i = 0; i < count; ++i) {
            Choice value;
            if (!(stream >> std::quoted(value.id) >> std::quoted(value.label)) || value.id.empty() ||
                value.id.size() > 100 || value.label.size() > 2048) return;
            values.push_back(std::move(value));
        }
    }
    startup_catalog = std::move(saved);
    catalog = startup_catalog;
}

void save_catalog() {
    if (catalog.video_devices.empty() || catalog.video_formats.empty()) return;
    const auto path = catalog_path();
    if (path.empty()) return;
    // RetroArch resolves saved option IDs when it first registers a profile.
    // Keep choices seen on other sources available until the active graph enumerates its own.
    for (const auto list : choice_lists) {
        auto& cached = startup_catalog.*list;
        for (const auto& entry : catalog.*list) {
            const auto found = std::find_if(cached.begin(), cached.end(),
                [&](const Choice& cached_entry) { return cached_entry.id == entry.id; });
            if (found != cached.end()) *found = entry;
            else if (cached.size() < 4096) cached.push_back(entry);
        }
    }
    auto temporary = path;
    temporary += L".tmp";
    {
        std::ofstream stream(temporary, std::ios::trunc);
        for (auto list : choice_lists) {
            const auto& values = startup_catalog.*list;
            stream << values.size() << '\n';
            for (const auto& entry : values)
                stream << std::quoted(entry.id) << ' ' << std::quoted(entry.label) << '\n';
        }
        stream.close();
        if (!stream) return;
    }
    MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string read(const char* key, const char* default_value) {
    retro_variable variable{key, nullptr};
    if (!environment || !environment(RETRO_ENVIRONMENT_GET_VARIABLE, &variable) || !variable.value)
        return default_value;
    return variable.value;
}

bool set_option(const char* key, const char* value) {
    retro_variable change{key, value};
    return environment(RETRO_ENVIRONMENT_SET_VARIABLE, &change);
}

std::string take_crop_option(const char* key, std::string& previous) {
    auto value = read(key, "idle");
    auto command = value != "idle" && value != previous ? value : std::string{};
    if (!command.empty() && set_option(key, "idle")) value = "idle";
    previous = std::move(value);
    return command;
}

void log(enum retro_log_level level, const std::string& message) {
    if (log_printf) log_printf(level, "%s%s\n", prefix, message.c_str());
}

void message(const std::string& text, bool warning = false) {
    log(warning ? RETRO_LOG_WARN : RETRO_LOG_INFO, text);
    retro_message_ext ext{text.c_str(), 4500, warning ? 2u : 1u,
        warning ? RETRO_LOG_WARN : RETRO_LOG_INFO,
        RETRO_MESSAGE_TARGET_OSD, RETRO_MESSAGE_TYPE_NOTIFICATION, -1};
    if (!environment(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &ext)) {
        retro_message basic{text.c_str(), 180};
        environment(RETRO_ENVIRONMENT_SET_MESSAGE, &basic);
    }
}

struct Options {
    std::vector<retro_core_option_v2_definition> definitions;
    std::deque<std::string> strings;
    std::vector<std::pair<const char*, std::string>> remembered;

    const char* keep(std::string value) {
        strings.push_back(std::move(value));
        return strings.back().c_str();
    }
    void add(const char* key, const char* label, const char* category, const char* help,
             std::vector<Choice> choices, const char* fallback, size_t page = 0) {
        retro_core_option_v2_definition option{};
        option.key = key;
        option.desc = label;
        option.category_key = category;
        option.info = help;
        option.default_value = fallback;
        const auto saved = read(key, fallback);
        constexpr size_t capacity = RETRO_NUM_CORE_OPTION_VALUES_MAX - 1;
        const size_t begin = std::min(page * (capacity - 2), choices.size());
        const size_t end = std::min(begin + capacity - 2, choices.size());
        size_t index{};
        const auto append = [&](const Choice& choice) {
            option.values[index++] = {keep(choice.id), keep(choice.label)};
        };
        if (choices.size() <= capacity) {
            for (const auto& choice : choices) append(choice);
        } else {
            append(choices[0]);
            for (size_t pos = std::max<size_t>(1, begin); pos < end; ++pos) append(choices[pos]);
            const auto selected = std::find_if(choices.begin(), choices.end(),
                [&](const auto& choice) { return choice.id == saved; });
            if (selected != choices.end() && selected != choices.begin() &&
                (size_t(selected - choices.begin()) < begin || size_t(selected - choices.begin()) >= end))
                append(*selected);
        }
        if (std::any_of(option.values, option.values + index,
                        [&](const auto& entry) { return saved == entry.value; }))
            remembered.emplace_back(key, saved);
        definitions.push_back(option);
    }

    void dynamic(const char* key, const char* label, const char* group, const char* help,
                 const std::vector<Choice>& source, const char* default_label, size_t page) {
        std::vector<Choice> values{{"default", default_label}};
        values.insert(values.end(), source.begin(), source.end());
        add(key, label, group, help, std::move(values), "default", page);
    }
};

void display_options(const Settings& current) {
    const bool audio_on = current.capture.audio_mode != "disabled";
    const bool show_fields = current.processing.scan != "progressive";
    const bool packed_yuv = !active_pixel || *active_pixel == Pixel::Yuy2 || *active_pixel == Pixel::Uyvy;
    const bool yuv_input = packed_yuv || *active_pixel == Pixel::Nv12;
    const struct { const char* key; bool visible; } visibility[] = {
        {"dshow_standard", !catalog.standards.empty()},
        {"dshow_audio_device", audio_on},
        {"dshow_audio_input", audio_on && !catalog.audio_inputs.empty()},
        {"dshow_audio_format", audio_on && !catalog.audio_formats.empty()},
        {"dshow_offset", audio_on},
        {"dshow_audio_buffer", audio_on},
        {"dshow_manual_fps", current.rate_mode == RateMode::Manual},
        {"dshow_deinterlace", show_fields && current.processing.scan != "extract"},
        {"dshow_field_order", show_fields},
        {"dshow_anti_flicker", show_fields},
        {"dshow_reduce_flicker", false},
        {"dshow_extract_flicker_method", false},
        {"dshow_downscale_filter", false},
        {"dshow_downscale_reduce_flicker", false},
        {"dshow_downscale_edge_lock", false},
        {"dshow_scale_custom_width", current.custom_scale_width},
        {"dshow_scale_custom_height", current.custom_scale_height},
        {"dshow_scale_fit", current.processing.scale.width != 0 && current.processing.scale.height != 0},
        {"dshow_scale_filter", current.processing.scale.width != 0 || current.processing.scale.height != 0},
        {"dshow_crop_coordinates", current.processing.scale.width != 0 || current.processing.scale.height != 0},
        {"dshow_sync_buffer", current.target_fps > 0},
        {"dshow_pacing", current.target_fps == 0},
        {"dshow_chroma_x", packed_yuv},
        {"dshow_black", yuv_input},
        {"dshow_white", yuv_input},
        {"dshow_saturation", yuv_input},
        {"dshow_hue", yuv_input},
        {"dshow_page", std::max({catalog.video_formats.size(), catalog.audio_formats.size(),
            catalog.video_devices.size(), catalog.audio_devices.size(), catalog.video_inputs.size(),
            catalog.audio_inputs.size(), catalog.standards.size()}) >= RETRO_NUM_CORE_OPTION_VALUES_MAX - 1}
    };
    for (const auto& item : visibility) {
        retro_core_option_display option{item.key, item.visible};
        environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option);
    }
}

std::vector<Choice> pixel_offsets(int limit, int step, const char* unit = " px") {
    std::vector<Choice> values;
    for (int offset = -limit; offset <= limit; offset += step) {
        auto value = std::to_string(offset);
        values.push_back({value, (offset > 0 ? "+" : "") + value + unit});
    }
    return values;
}

void publish_options(bool restore = true, bool legacy = false) {
    Options list;
    const size_t page = size_t(std::max(1, std::atoi(page_value.c_str())) - 1);
    list.dynamic("dshow_video_device", "Video Device", "video", "Default opens the first enumerated capture device.",
                 catalog.video_devices, "Default device", page);
    list.dynamic("dshow_video_input", "Video Input Source", "video", "Default uses the current route when available.",
                 catalog.video_inputs, "Default route", page);
    list.dynamic("dshow_standard", "Analog Video Standard", "video", "Current uses the decoder's existing standard.",
                 catalog.standards, "Current standard", page);
    list.dynamic("dshow_video_format", "Video Capture Format", "video", "Each option is one negotiated capture tuple.",
                 catalog.video_formats, "Default supported format", page);
    list.add("dshow_scan", "Input Scan Mode", "processing", "Auto uses reported scan and field metadata.",
        {{"auto","Auto"},{"progressive","Progressive"},{"interlaced","Interlaced"},{"extract","Field Extraction"}}, "auto");
    std::vector<Choice> methods{{"bob","Bob"},{"weave","Weave"},{"mad","Motion Adaptive"},
                                {"yadif2x","OBS YADIF 2x"}};
    if (legacy) methods.push_back({"yadif2x_downscale","YADIF 2x + Downscale"});
    list.add("dshow_deinterlace", "Deinterlacing Method", "processing",
        "Field-rate methods output one frame per field. Select output dimensions under Output Scaling.",
        std::move(methods), "bob");
    list.add("dshow_field_order", "Field Order", "processing", "Auto falls back to top field first when order is unknown.",
        {{"auto","Auto"},{"tff","TFF"},{"bff","BFF"}}, "auto");
    std::vector<Choice> vertical_filters;
    for (const auto& entry : downscale_filters) vertical_filters.push_back({entry.key, entry.label});
    list.add("dshow_anti_flicker", "Anti-Flicker", "processing",
        "Default uses Adaptive for Bob and Field Extraction. Edge Lock targets stationary high-contrast edges.",
        {{"default","Default"},{"off","Off"},{"adaptive","Adaptive Anti-Flicker"},{"edge_lock","Edge Lock"}}, "default");
    if (legacy) {
        list.add("dshow_reduce_flicker", "Field Flicker Reduction", "processing", "",
                 {{"on","On"},{"off","Off"}}, "on");
        list.add("dshow_extract_flicker_method", "Field Extraction Flicker Method", "processing", "",
                 {{"adaptive","Adaptive"},{"edge_lock","Edge Lock"}}, "adaptive");
        list.add("dshow_downscale_filter", "240p Downscale Filter", "processing", "", vertical_filters, "box");
        list.add("dshow_downscale_reduce_flicker", "240p Adaptive Anti-Flicker", "processing", "",
                 {{"off","Off"},{"on","On"}}, "off");
        list.add("dshow_downscale_edge_lock", "240p Edge Lock", "processing", "",
                 {{"off","Off"},{"on","On"}}, "off");
    }
    list.add("dshow_scale_width", "Output Width", "scaling",
        "Reduce the processed image width. Crop Coordinates controls the order.",
        {{"native","Native"},{"half","Half Width"},{"custom","Custom"}}, "native");
    list.add("dshow_scale_height", "Output Height", "scaling",
        "Reduce the processed image height. Half Height gives 240p from 480-line output.",
        {{"native","Native"},{"half","Half Height"},{"200","200p"},{"240","240p"},{"288","288p"},
         {"480","480p"},{"custom","Custom"}}, "native");
    std::vector<Choice> widths, heights;
    for (int width = 16; width <= 1920; width += 16) {
        const auto value = std::to_string(width);
        widths.push_back({value, value});
    }
    for (int height = 10; height <= 1080; height += 10) {
        const auto value = std::to_string(height);
        heights.push_back({value, value});
    }
    list.add("dshow_scale_custom_width", "Custom Width", "scaling",
             "Maximum output width in pixels.", std::move(widths), "640");
    list.add("dshow_scale_custom_height", "Custom Height", "scaling",
             "Maximum output height in pixels.", std::move(heights), "240");
    list.add("dshow_scale_fit", "Fit to Output", "scaling",
        "When both axes are selected, stretch, center with black padding, or center crop. Targets are limited to the cropped input dimensions.",
        {{"stretch","Stretch"},{"pad","Pad"},{"crop","Center Crop"}}, "stretch");
    list.add("dshow_scale_filter", "Scaling Filter", "scaling",
        "Nearest Even and Odd differ only on exact 2:1 axes. Other ratios use center-phase nearest.",
        std::move(vertical_filters), "box");
    list.add("dshow_crop_coordinates", "Crop Coordinates", "crop",
        "Input Pixels crop before scaling. Scaled Pixels crop the resized image.",
        {{"input","Input Pixels"},{"scaled","Scaled Pixels"}}, "input");
    list.add("dshow_dar", "Display Aspect Ratio", "processing", "Select Core Provided in RetroArch to use this ratio.",
        {{"auto","Auto"},{"4_3","4:3"},{"5_4","5:4"},{"16_9","16:9"},{"16_10","16:10"},
         {"21_9","21:9"},{"par","1:1 PAR"}}, "auto");
    list.add("dshow_matrix", "YUV Color Matrix", "processing", "Auto uses metadata, then SD/HD defaults.",
        {{"auto","Auto"},{"601","BT.601"},{"709","BT.709"}}, "auto");
    list.add("dshow_range", "Input Color Range", "processing", "Auto uses metadata when present.",
        {{"auto","Auto"},{"1","Limited"},{"2","Full"}}, "auto");
    std::vector<Choice> chroma, saturation;
    for (int offset = -16; offset <= 16; ++offset) {
        const auto value = std::to_string(offset / 2.0);
        chroma.push_back({std::to_string(offset), value.substr(0, value.find('.') + 2) + " px"});
    }
    for (int amount = 0; amount <= 200; amount += 5) {
        const auto value = std::to_string(amount);
        saturation.push_back({value, value + "%"});
    }
    list.add("dshow_chroma_x", "Horizontal Chroma Offset", "color",
             "YUY2 and UYVY only. Positive shifts color to the right without moving luma.", std::move(chroma), "0");
    list.add("dshow_black", "Black Level Offset", "color",
             "YUV only. Adjust the input code value that maps to black.", pixel_offsets(32, 1, ""), "0");
    list.add("dshow_white", "White Level Offset", "color",
             "YUV only. Adjust the input code value that maps to white.", pixel_offsets(32, 1, ""), "0");
    list.add("dshow_saturation", "Saturation", "color",
             "YUV only. Scale chroma before RGB conversion.", std::move(saturation), "100");
    list.add("dshow_hue", "Hue Rotation", "color",
             "YUV only. Rotate the U/V plane in degrees.", pixel_offsets(180, 5, " deg"), "0");
    const auto coarse = pixel_offsets(crop_limit, 5);
    const auto fine = pixel_offsets(2, 1);
    for (const auto& edge : crop_edges) {
        list.add(edge.key, edge.label, "crop",
            "Positive trims this edge. Negative extends it. Pixels outside capture are black.", coarse, "0");
        list.add(edge.fine_key, edge.fine_label, "crop", "Add -2 to +2 output pixels to this edge.", fine, "0");
    }
    list.add("dshow_auto_crop", "Auto Crop", "crop",
        "Scan for stable borders, clear the active result, or save and restore it for this source profile.",
        {{"idle","Ready"},{"scan","Scan Once"},{"clear","Clear Result"},
         {"save","Save Result"},{"restore","Restore Saved Result"}}, "idle");
    list.add("dshow_crop_reset", "Reset Crop", "crop",
        "Set all four edges and fine adjustments to zero and clear the detected viewport.",
        {{"idle","Ready"},{"reset","Reset All to 0"}}, "idle");
    list.add("dshow_audio_mode", "Audio Source", "audio", "Integrated uses the video filter or an identifiable paired audio device.",
        {{"disabled","Disabled"},{"integrated","Integrated"},{"external","External"}}, "disabled");
    list.dynamic("dshow_audio_device", "Audio Device", "audio", "Select an external device or identify a separate endpoint belonging to the capture device.",
                 catalog.audio_devices, "Default device", page);
    list.dynamic("dshow_audio_input", "Audio Input Source", "audio", "Select the audio route or capture pin.",
                 catalog.audio_inputs, "Default route", page);
    list.dynamic("dshow_audio_format", "Audio Capture Format", "audio", "Actual negotiated PCM sample rate is preserved.",
                 catalog.audio_formats, "Default PCM format", page);
    std::vector<Choice> offsets;
    for (int offset = -200; offset <= 200; offset += 5) {
        auto text = std::to_string(offset);
        offsets.push_back({text, (offset > 0 ? "+" : "") + text + " ms"});
    }
    list.add("dshow_offset", "A/V Sync Offset", "audio", "Positive delays audio. Negative delays video.",
             std::move(offsets), "0");
    list.add("dshow_audio_buffer", "Audio Buffer Target", "audio",
             "Core PCM buffer target before the positive sync offset. Lower values need steadier input.",
             {{"20","20 ms"},{"30","30 ms"},{"50","50 ms"},{"100","100 ms"}}, "30");
    list.add("dshow_rate_mode", "Capture Frame Rate", "capture",
             "Timing of incoming DirectShow samples. Measured applies one stable result per capture session.",
             {{"negotiated","Negotiated FPS"},{"measured","Measured FPS"},{"manual","Manual Override"}}, "negotiated");
    std::vector<Choice> rates;
    for (const auto& entry : capture_rates) rates.push_back({entry.key, entry.label});
    list.add("dshow_manual_fps", "Manual Capture FPS", "capture",
             "Rate of incoming samples. Paired field processing can emit two outputs per sample.",
             rates, "30");
    rates.insert(rates.begin(), {"native", "Follow Processed Input"});
    list.add("dshow_output_fps", "Output Frame Rate", "capture",
        "Use a separate presentation clock with frame selection and repeats. Display refresh depends on RetroArch and the display.",
        std::move(rates), "native");
    list.add("dshow_sync_buffer", "Frame Sync Buffer", "capture",
        "One output period buffers delivery jitter. Minimum uses the latest eligible frame without this extra period.",
        {{"buffered","One Output Period"},{"minimum","Minimum"}}, "buffered");
    list.add("dshow_reinitialize", "Reinitialize Capture", "capture", "Change this value in either direction to restart capture.",
             {{"a","A"},{"b","B"}}, "a");
    list.add("dshow_pacing", "Presentation Pacing", "capture",
             "Balanced uses the standard schedule. Low Latency reduces waiting. Smooth buffers one output period at startup.",
             {{"balanced","Balanced"},{"low_latency","Low Latency"},{"smooth","Smooth"}}, "balanced");
    list.add("dshow_diagnostics", "Capture Diagnostics", "capture", "Log latency, pacing and buffer statistics every five seconds.",
             {{"off","Off"},{"on","On"}}, "off");
    const auto most = std::max({catalog.video_formats.size(), catalog.audio_formats.size(),
        catalog.video_devices.size(), catalog.audio_devices.size(), catalog.video_inputs.size(),
        catalog.audio_inputs.size(), catalog.standards.size()});
    std::vector<Choice> pages;
    for (size_t p = 1; p <= std::max<size_t>(1, (most + 124) / 125); ++p) {
        auto num = std::to_string(p);
        pages.push_back({num, num});
    }
    list.add("dshow_page", "Capture Options Page", "capture", "Browse additional devices and formats.",
             std::move(pages), "1");
    list.definitions.emplace_back();
    retro_core_options_v2 options{categories, list.definitions.data()};
    environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &options);
    for (const auto& [key, saved] : list.remembered) {
        if (!restore) break;
        if (read(key, "") == saved) continue;
        retro_variable opt{key, saved.c_str()};
        environment(RETRO_ENVIRONMENT_SET_VARIABLE, &opt);
    }
    display_options(settings);
}

void migrate_flicker_and_scaling() {
    const auto scan = read("dshow_scan", "auto");
    const auto method = read("dshow_deinterlace", "bob");
    if (method == "yadif2x_downscale") {
        const auto filter = read("dshow_downscale_filter", "box");
        const bool edge_lock = read("dshow_downscale_edge_lock", "off") == "on";
        const bool adaptive = read("dshow_downscale_reduce_flicker", "off") == "on";
        if (scan != "progressive" && scan != "extract") {
            set_option("dshow_scale_width", "native");
            set_option("dshow_scale_height", "half");
            set_option("dshow_scale_filter", filter.c_str());
            set_option("dshow_crop_coordinates", "scaled");
            if (read("dshow_anti_flicker", "default") == "default")
                set_option("dshow_anti_flicker", edge_lock ? "edge_lock" : adaptive ? "adaptive" : "off");
        }
        set_option("dshow_deinterlace", "yadif2x");
    }
    if (read("dshow_anti_flicker", "default") != "default") return;
    if (scan == "extract" || method == "bob") {
        if (read("dshow_reduce_flicker", "on") == "off")
            set_option("dshow_anti_flicker", "off");
        else if (scan == "extract" && read("dshow_extract_flicker_method", "adaptive") == "edge_lock")
            set_option("dshow_anti_flicker", "edge_lock");
    }
}

Settings read_settings() {
    Settings current;
    auto& request = current.capture;
    request.video = read("dshow_video_device", "default");
    request.input = read("dshow_video_input", "default");
    request.standard = read("dshow_standard", "default");
    request.video_format = read("dshow_video_format", "default");
    request.audio_mode = read("dshow_audio_mode", "disabled");
    request.audio = read("dshow_audio_device", "default");
    request.audio_input = read("dshow_audio_input", "default");
    request.audio_format = read("dshow_audio_format", "default");
    current.processing.scan = read("dshow_scan", "auto");
    current.processing.method = read("dshow_deinterlace", "bob");
    current.processing.order = read("dshow_field_order", "auto");
    const auto flicker = read("dshow_anti_flicker", "default");
    if (flicker == "off") current.processing.flicker = FlickerReduction::Off;
    if (flicker == "adaptive") current.processing.flicker = FlickerReduction::Adaptive;
    if (flicker == "edge_lock") current.processing.flicker = FlickerReduction::EdgeLock;
    auto& scale = current.processing.scale;
    const auto width = read("dshow_scale_width", "native");
    const auto height = read("dshow_scale_height", "native");
    current.custom_scale_width = width == "custom";
    current.custom_scale_height = height == "custom";
    scale.width = width == "half" ? -1 : width == "custom" ?
        std::clamp(std::atoi(read("dshow_scale_custom_width", "640").c_str()), 16, 1920) : 0;
    scale.height = height == "half" ? -1 : height == "custom" ?
        std::clamp(std::atoi(read("dshow_scale_custom_height", "240").c_str()), 10, 1080) :
        std::clamp(std::atoi(height.c_str()), 0, 480);
    const auto fit = read("dshow_scale_fit", "stretch");
    if (fit == "pad") scale.fit = ScaleFit::Pad;
    if (fit == "crop") scale.fit = ScaleFit::Crop;
    const auto scale_filter = read("dshow_scale_filter", "box");
    for (const auto& entry : downscale_filters)
        if (scale_filter == entry.key) scale.filter = entry.filter;
    scale.before_crop = read("dshow_crop_coordinates", "input") == "scaled";
    auto& color = current.processing.color;
    color.chroma_half_px = std::clamp(std::atoi(read("dshow_chroma_x", "0").c_str()), -16, 16);
    color.black = std::clamp(std::atoi(read("dshow_black", "0").c_str()), -32, 32);
    color.white = 255 + std::clamp(std::atoi(read("dshow_white", "0").c_str()), -32, 32);
    color.saturation = std::clamp(std::atoi(read("dshow_saturation", "100").c_str()), 0, 200);
    color.hue = std::clamp(std::atoi(read("dshow_hue", "0").c_str()), -180, 180);
    current.processing.matrix = std::atoi(read("dshow_matrix", "auto").c_str());
    current.processing.range = std::atoi(read("dshow_range", "auto").c_str());
    const auto crop_offset = [](const char* coarse, const char* fine) {
        const auto main = std::clamp(std::atoi(read(coarse, "0").c_str()), -crop_limit, crop_limit);
        const auto adjust = std::clamp(std::atoi(read(fine, "0").c_str()), -2, 2);
        return std::clamp(main + adjust, -crop_limit, crop_limit);
    };
    for (const auto& edge : crop_edges)
        current.processing.crop.*edge.value = crop_offset(edge.key, edge.fine_key);
    current.dar = read("dshow_dar", "auto");
    current.offset_ms = std::clamp(std::atoi(read("dshow_offset", "0").c_str()), -200, 200);
    const auto buffer = read("dshow_audio_buffer", "30");
    if (buffer == "20" || buffer == "50" || buffer == "100")
        current.audio_buffer_ms = unsigned(std::atoi(buffer.c_str()));
    const auto rate_mode = read("dshow_rate_mode", "negotiated");
    if (rate_mode == "measured") current.rate_mode = RateMode::Measured;
    if (rate_mode == "manual") current.rate_mode = RateMode::Manual;
    const auto manual_rate = read("dshow_manual_fps", "30");
    const auto output_rate = read("dshow_output_fps", "native");
    for (const auto& entry : capture_rates) {
        if (manual_rate == entry.key) current.manual_fps = entry.fps;
        if (output_rate == entry.key) current.target_fps = entry.fps;
    }
    current.sync_buffered = read("dshow_sync_buffer", "buffered") == "buffered";
    current.diagnostic = read("dshow_diagnostics", "off") == "on";
    const auto pacing = read("dshow_pacing", "balanced");
    if (pacing == "low_latency") current.pacing = Pacing::LowLatency;
    if (pacing == "smooth") current.pacing = Pacing::Smooth;
    return current;
}

void reset_option(const char* key, std::string& value) {
    if (value == "default") return;
    value = "default";
    set_option(key, "default");
}

void update() {
    auto next = read_settings();
    next.profile = settings.profile;
    auto& n = next.capture;
    const auto& o = settings.capture;
    if (n.video != o.video) reset_option("dshow_video_input", n.input);
    if (n.video != o.video || n.input != o.input) reset_option("dshow_standard", n.standard);
    if (n.video != o.video || n.input != o.input || n.standard != o.standard)
        reset_option("dshow_video_format", n.video_format);
    if (n.audio != o.audio || n.audio_mode != o.audio_mode ||
        (n.audio_mode == "integrated" && n.video != o.video))
        reset_option("dshow_audio_input", n.audio_input);
    if (n.audio != o.audio || n.audio_mode != o.audio_mode || n.audio_input != o.audio_input ||
        (n.audio_mode == "integrated" && n.video != o.video))
        reset_option("dshow_audio_format", n.audio_format);

    bool toggle = read("dshow_reinitialize", "a") == "b";
    const bool rebuild = toggle != reinitialize_value || n.video != o.video || n.input != o.input ||
        n.standard != o.standard || n.video_format != o.video_format || n.audio_mode != o.audio_mode ||
        n.audio != o.audio || n.audio_input != o.audio_input || n.audio_format != o.audio_format;
    auto& crop = next.processing.crop;
    const auto& old_crop = settings.processing.crop;
    crop.revision = old_crop.revision;
    crop.action = old_crop.action;
    const auto auto_crop = take_crop_option("dshow_auto_crop", last_auto_crop_option);
    const auto reset_crop = take_crop_option("dshow_crop_reset", last_reset_crop_option);
    if (reset_crop == "reset") {
        ++crop.revision;
        crop.action = CropAction::Reset;
        for (const auto& edge : crop_edges) {
            crop.*edge.value = 0;
            set_option(edge.key, "0");
            set_option(edge.fine_key, "0");
        }
    } else if (!auto_crop.empty()) {
        ++crop.revision;
        if (auto_crop == "scan") {
            crop.action = CropAction::Detect;
            message("Auto Crop: scanning for stable borders");
        } else if (auto_crop == "save") crop.action = CropAction::Save;
        else if (auto_crop == "restore") crop.action = CropAction::Restore;
        else crop.action = CropAction::Clear;
    }
    const bool changed = rebuild || next.processing.scan != settings.processing.scan ||
        next.processing.method != settings.processing.method || next.processing.order != settings.processing.order ||
        next.processing.flicker != settings.processing.flicker ||
        !(next.processing.scale == settings.processing.scale) || !(next.processing.color == settings.processing.color) ||
        next.processing.matrix != settings.processing.matrix || next.processing.range != settings.processing.range ||
        crop.top != old_crop.top || crop.left != old_crop.left || crop.right != old_crop.right ||
        crop.bottom != old_crop.bottom || crop.revision != old_crop.revision ||
        next.dar != settings.dar || next.offset_ms != settings.offset_ms || next.pacing != settings.pacing ||
        next.audio_buffer_ms != settings.audio_buffer_ms || next.rate_mode != settings.rate_mode ||
        next.manual_fps != settings.manual_fps || next.target_fps != settings.target_fps ||
        next.sync_buffered != settings.sync_buffered;
    if (next.diagnostic != settings.diagnostic) set_diagnostics(next.diagnostic);
    settings = std::move(next);
    reinitialize_value = toggle;
    auto page = read("dshow_page", "1");
    if (page != page_value) {
        page_value = std::move(page);
        publish_options();
    }
    display_options(settings);
    if (changed) session->configure(settings, rebuild);
}

std::string label(const std::vector<Choice>& choices, const std::string& id) {
    auto found = std::find_if(choices.begin(), choices.end(), [&](const auto& choice) { return choice.id == id; });
    return found == choices.end() ? "unavailable" : found->label;
}

void apply_result(Result result) {
    catalog = std::move(result.catalog);
    active_pixel = result.running ? std::optional<Pixel>{result.video.pixel} : std::nullopt;
    save_catalog();
    publish_options();
    if (settings.diagnostic) {
        for (const auto& device : catalog.audio_devices)
            log(RETRO_LOG_INFO, "Audio device: " + device.label + " [" + device.id + "]");
        for (const auto& format : catalog.video_formats)
            log(RETRO_LOG_INFO, "Video format: " + format.label + " [" + format.id + "]");
    }
    if (result.running) {
        const auto& c = catalog;
        log(RETRO_LOG_INFO, "Video " + label(c.video_devices, c.selected_video) +
            " / " + label(c.video_inputs, c.selected_input) +
            " / " + label(c.video_formats, c.selected_video_format) +
            " / TV " + label(c.standards, c.selected_standard) +
            " / scan " + settings.processing.scan + " (metadata " +
            (result.video.interlaced ? "interlaced" : "progressive or unspecified") + ")" +
            " / field order " + settings.processing.order);
        if (settings.processing.order == "auto" && result.video.first_parity < 0 &&
            settings.processing.scan != "progressive")
            log(RETRO_LOG_INFO, "No stream field-order flag. TFF fallback applies to paired fields needing an order.");
        if (result.audio.rate)
            log(RETRO_LOG_INFO, "Audio " + label(c.audio_devices, c.selected_audio) + " / " +
                label(c.audio_inputs, c.selected_audio_input) + " / " +
                label(c.audio_formats, c.selected_audio_format));
    }
    if (!result.audio_error.empty()) message(result.audio_error, true);
}

bool set_av(const OutputInfo& info) {
    auto updated = av;
    updated.geometry.base_width = info.width;
    updated.geometry.base_height = info.height;
    updated.geometry.max_width = std::max(av.geometry.max_width, info.max_width);
    updated.geometry.max_height = std::max(av.geometry.max_height, info.max_height);
    updated.geometry.aspect_ratio = info.dar;
    updated.timing = {info.fps, info.sample_rate};
    const bool full = av.timing.fps != updated.timing.fps || av.timing.sample_rate != updated.timing.sample_rate ||
        av.geometry.max_width != updated.geometry.max_width || av.geometry.max_height != updated.geometry.max_height;
    const bool geometry = av.geometry.base_width != info.width || av.geometry.base_height != info.height ||
        av.geometry.aspect_ratio != info.dar;
    if (full) {
        if (!environment(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &updated)) return false;
        fraction = 0.0;
    } else if (geometry) {
        if (!environment(RETRO_ENVIRONMENT_SET_GEOMETRY, &updated.geometry)) return false;
    }
    av = updated;
    if (full || geometry) {
        char detail[140];
        sprintf_s(detail, "Libretro output %ux%u, DAR %.4f, %.3f fps, %.0f Hz PCM",
                  info.width, info.height, info.dar, info.fps, info.sample_rate);
        log(RETRO_LOG_INFO, detail);
    }
    return true;
}
} // namespace

extern "C" {
RETRO_API void retro_set_environment(retro_environment_t cb) {
    environment = cb;
    bool support = true;
    environment(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &support);
    load_catalog();
    // The frontend must recognize old option values while loading saved .opt files.
    publish_options(false, true);
}
RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { audio_sample = cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t) {}
RETRO_API unsigned retro_api_version() { return RETRO_API_VERSION; }
RETRO_API void retro_init() {
    retro_log_callback logger{};
    if (environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logger)) log_printf = logger.log;
}
RETRO_API void retro_deinit() { session.reset(); log_printf = nullptr; }
RETRO_API void retro_get_system_info(retro_system_info* info) {
    *info = {"DirectShow Capture", "0.5.1", "dscap", true, true};
}
RETRO_API void retro_get_system_av_info(retro_system_av_info* info) { *info = av; }
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}
RETRO_API void retro_reset() { if (session) session->configure(settings, true); }
RETRO_API bool retro_load_game(const retro_game_info* game) {
    try {
        CropProfile profile;
        if (game) {
            if (!game->path || !*game->path) return false;
            const auto path = std::filesystem::absolute(std::filesystem::u8path(game->path)).lexically_normal();
            if (!valid_profile(path)) {
                log(RETRO_LOG_ERROR, "Invalid DSCAP profile. Expected a standalone .dscap file containing DSCAP 1.");
                return false;
            }
            profile.content_path = path.u8string();
        }
        const auto directory = system_path();
        if (!directory.empty()) profile.directory = directory / "directshow-crop-v1";
        auto pixel = RETRO_PIXEL_FORMAT_XRGB8888;
        if (!environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &pixel)) return false;
        if (catalog.video_devices.empty()) load_catalog();
        migrate_flicker_and_scaling();
        publish_options();
        av = {{320, 240, 720 + 2 * crop_limit, 576 + 2 * crop_limit, 4.0f / 3}, {60.0, 48000.0}};
        fraction = 0;
        settings = read_settings();
        settings.profile = std::move(profile);
        reinitialize_value = read("dshow_reinitialize", "a") == "b";
        page_value = read("dshow_page", "1");
        next_diagnostics = {};
        last_status.clear();
        last_auto_crop_option = last_reset_crop_option = "idle";
        set_option("dshow_auto_crop", "idle");
        set_option("dshow_crop_reset", "idle");
        session = std::make_unique<Session>();
        set_diagnostics(settings.diagnostic);
        session->configure(settings, true);
        return true;
    } catch (const std::exception& error) {
        log(RETRO_LOG_ERROR, error.what());
        return false;
    }
}
RETRO_API bool retro_load_game_special(unsigned, const retro_game_info*, size_t) { return false; }
RETRO_API void retro_unload_game() {
    session.reset();
    catalog = {};
    active_pixel.reset();
    black.clear();
    pcm.clear();
}
RETRO_API void retro_run() {
    if (!session) return;
    if (input_poll) input_poll();
    bool has_update{};
    if (environment(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &has_update) && has_update) update();
    if (auto result = session->take_result()) apply_result(std::move(*result));
    auto output = session->playback();
    if (output.status != last_status) {
        last_status = output.status;
        message(last_status, last_status != "Capturing" &&
            last_status != "Waiting for input" && last_status != "Configuring DirectShow capture");
    }
    if (!set_av(output.info)) {
        if (output.info.fps != av.timing.fps) {
            if (output.sync_active) session->reject_sync();
            else if (output.rate_overridden) session->reject_rate();
        }
        output.frame.reset();
    }
    if (output.sync_rejected)
        message("Output FPS: frontend rejected the timing change, following processed input", true);
    switch (output.rate_notice) {
    case RateNotice::Pts: message("Capture FPS: stable DirectShow timestamps applied"); break;
    case RateNotice::Arrival: message("Capture FPS: stable sample arrival rate applied"); break;
    case RateNotice::Mismatch: message("Capture FPS: manual timing differs from the measured input rate", true); break;
    case RateNotice::Rejected: message("Capture FPS: frontend rejected the timing change, using negotiated FPS", true); break;
    case RateNotice::None: break;
    }
    switch (output.crop_result) {
    case CropResult::Detected: message("Auto Crop: detected viewport applied"); break;
    case CropResult::NoBorders: message("Auto Crop: no stable borders found"); break;
    case CropResult::Cleared: message("Auto Crop: detected viewport cleared"); break;
    case CropResult::Reset: message("Crop: all edges reset to 0"); break;
    case CropResult::Saved: message("Auto Crop: viewport saved for this source"); break;
    case CropResult::Restored: message("Auto Crop: saved viewport applied"); break;
    case CropResult::NoCapture: message("Auto Crop: wait for live video with the current settings", true); break;
    case CropResult::NoViewport: message("Auto Crop: scan for borders before saving", true); break;
    case CropResult::NoSavedViewport: message("Auto Crop: no saved viewport matches this source", true); break;
    case CropResult::InvalidSavedViewport: message("Auto Crop: saved viewport is invalid or incompatible", true); break;
    case CropResult::StorageUnavailable: message("Auto Crop: system directory is unavailable for viewport storage", true); break;
    case CropResult::None: break;
    }
    const auto w = av.geometry.base_width, h = av.geometry.base_height;
    if (video) {
        if (output.frame && output.frame->width == w && output.frame->height == h) {
            const bool timed = settings.diagnostic && output.timing.generation == timing_generation;
            const auto handoff = timed ? Clock::now() : Clock::time_point{};
            video(output.frame->pixels.data(), w, h, w * sizeof(uint32_t));
            if (timed) record_video_timing(output.timing, handoff);
        } else {
            last_handoff = {};
            black.resize(size_t(w) * h, 0);
            video(black.data(), w, h, w * sizeof(uint32_t));
        }
    }
    if (output.info.audio_enabled && output.audio_slots) {
        fraction += output.audio_slots * av.timing.sample_rate / av.timing.fps;
        auto frames = size_t(fraction);
        fraction -= double(frames);
        double depth{};
        session->audio(frames, settings.diagnostic, pcm, settings.diagnostic ? &depth : nullptr);
        if (settings.diagnostic && frames) timing_buckets[PcmDepth].add(depth);
        if (audio_batch && frames) audio_batch(pcm.data(), frames);
        else if (audio_sample)
            for (size_t i = 0; i < frames; ++i) audio_sample(pcm[2 * i], pcm[2 * i + 1]);
    }
    if (settings.diagnostic && Clock::now() >= next_diagnostics) {
        next_diagnostics = Clock::now() + std::chrono::seconds(5);
        log(RETRO_LOG_INFO, session->diagnostics());
        std::string summary = "timing_ms(n,mean,p50,p95,p99) ids=" + std::to_string(first_sample_id) +
                              "-" + std::to_string(last_sample_id);
        bool has_stats{};
        for (size_t i = 0; i < timing_buckets.size(); ++i) {
            const auto stats = timing_buckets[i].take();
            if (!stats.count) continue;
            char field[100];
            sprintf_s(field, " %s=%zu,%.3f,%.3f,%.3f,%.3f", timing_names[i], stats.count,
                      stats.mean, stats.p50, stats.p95, stats.p99);
            summary += field;
            if (i == Interval && stats.mean > 0) {
                sprintf_s(field, " delivered_fps=%.3f", 1000.0 / stats.mean);
                summary += field;
            }
            has_stats = true;
        }
        if (has_stats) log(RETRO_LOG_INFO, summary);
        first_sample_id = last_sample_id = 0;
    }
}
RETRO_API unsigned retro_get_region() { return av.timing.fps > 49 && av.timing.fps < 51 ? RETRO_REGION_PAL : RETRO_REGION_NTSC; }
RETRO_API size_t retro_serialize_size() { return 0; }
RETRO_API bool retro_serialize(void*, size_t) { return false; }
RETRO_API bool retro_unserialize(const void*, size_t) { return false; }
RETRO_API void retro_cheat_reset() {}
RETRO_API void retro_cheat_set(unsigned, bool, const char*) {}
RETRO_API void* retro_get_memory_data(unsigned) { return nullptr; }
RETRO_API size_t retro_get_memory_size(unsigned) { return 0; }
} // extern "C"
