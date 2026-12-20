// SPDX-License-Identifier: GPL-3.0-or-later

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
retro_system_av_info av{};
std::vector<uint32_t> black;
std::vector<int16_t> pcm;
double fraction{};
bool reinitialize_value{};
std::string last_status;
std::string last_auto_crop_option{"idle"}, last_reset_crop_option{"idle"};
Clock::time_point next_diagnostics{};
std::string page_value{"1"};

retro_core_option_v2_category categories[] = {
    {"video", "Video Capture", "DirectShow video device, input and negotiated format."},
    {"processing", "Video Processing", "Scan mode, field processing, colors and display aspect ratio."},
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

std::filesystem::path catalog_path() {
    const char* directory = nullptr;
    if (!environment || !environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &directory) ||
        !directory || !*directory) return {};
    return std::filesystem::u8path(directory) / "directshow-capture-options-v1.txt";
}

void load_catalog() {
    const auto path = catalog_path();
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
    catalog = std::move(saved);
}

void save_catalog() {
    if (catalog.video_devices.empty() || catalog.video_formats.empty()) return;
    const auto path = catalog_path();
    if (path.empty()) return;
    auto temporary = path;
    temporary += L".tmp";
    {
        std::ofstream stream(temporary, std::ios::trunc);
        for (auto list : choice_lists) {
            const auto& values = catalog.*list;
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
    const bool show_downscale = show_fields && current.processing.scan != "extract" &&
        current.processing.method == "yadif2x_downscale";
    const struct { const char* key; bool visible; } visibility[] = {
        {"dshow_standard", !catalog.standards.empty()},
        {"dshow_audio_device", audio_on},
        {"dshow_audio_input", audio_on && !catalog.audio_inputs.empty()},
        {"dshow_audio_format", audio_on && !catalog.audio_formats.empty()},
        {"dshow_offset", audio_on},
        {"dshow_deinterlace", show_fields && current.processing.scan != "extract"},
        {"dshow_field_order", show_fields},
        {"dshow_reduce_flicker", show_fields &&
            (current.processing.scan == "extract" || current.processing.method == "bob")},
        {"dshow_extract_flicker_method", current.processing.scan == "extract" && current.processing.reduce_flicker},
        {"dshow_downscale_filter", show_downscale},
        {"dshow_downscale_reduce_flicker", show_downscale},
        {"dshow_page", std::max({catalog.video_formats.size(), catalog.audio_formats.size(),
            catalog.video_devices.size(), catalog.audio_devices.size(), catalog.video_inputs.size(),
            catalog.audio_inputs.size(), catalog.standards.size()}) >= RETRO_NUM_CORE_OPTION_VALUES_MAX - 1}
    };
    for (const auto& item : visibility) {
        retro_core_option_display option{item.key, item.visible};
        environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option);
    }
}

std::vector<Choice> pixel_offsets(int limit, int step) {
    std::vector<Choice> values;
    for (int offset = -limit; offset <= limit; offset += step) {
        auto value = std::to_string(offset);
        values.push_back({value, (offset > 0 ? "+" : "") + value + " px"});
    }
    return values;
}

void publish_options(bool restore = true) {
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
    list.add("dshow_deinterlace", "Deinterlacing Method", "processing",
        "Field-rate methods output one frame per field. YADIF 2x + Downscale also halves the output height.",
        {{"bob","Bob"},{"weave","Weave"},{"mad","Motion Adaptive"},{"yadif2x","OBS YADIF 2x"},
         {"yadif2x_downscale","YADIF 2x + Downscale"}}, "bob");
    list.add("dshow_field_order", "Field Order", "processing", "Auto falls back to top field first when order is unknown.",
        {{"auto","Auto"},{"tff","TFF"},{"bff","BFF"}}, "auto");
    list.add("dshow_reduce_flicker", "Field Flicker Reduction", "processing",
        "Stabilize still areas in Field Extraction and Bob while preserving field-rate motion.",
        {{"on","On"},{"off","Off"}}, "on");
    list.add("dshow_extract_flicker_method", "Field Extraction Flicker Method", "processing",
        "Edge Lock holds stationary vertical row transitions to the preferred field, including one-row field displacement.",
        {{"adaptive","Adaptive"},{"edge_lock","Edge Lock"}}, "adaptive");
    std::vector<Choice> vertical_filters;
    for (const auto& entry : downscale_filters) vertical_filters.push_back({entry.key, entry.label});
    list.add("dshow_downscale_filter", "240p Downscale Filter", "processing",
        "Filter vertical rows only. Nearest Even and Odd select the same row phase for both fields.",
        std::move(vertical_filters), "box");
    list.add("dshow_downscale_reduce_flicker", "240p Adaptive Anti-Flicker", "processing",
        "Use nearby original field pixels for reconstructed rows in still areas before downscaling.",
        {{"off","Off"},{"on","On"}}, "off");
    list.add("dshow_dar", "Display Aspect Ratio", "processing", "Select Core Provided in RetroArch to use this ratio.",
        {{"auto","Auto"},{"4_3","4:3"},{"5_4","5:4"},{"16_9","16:9"},{"16_10","16:10"},
         {"21_9","21:9"},{"par","1:1 PAR"}}, "auto");
    list.add("dshow_matrix", "YUV Color Matrix", "processing", "Auto uses metadata, then SD/HD defaults.",
        {{"auto","Auto"},{"601","BT.601"},{"709","BT.709"}}, "auto");
    list.add("dshow_range", "Input Color Range", "processing", "Auto uses metadata when present.",
        {{"auto","Auto"},{"1","Limited"},{"2","Full"}}, "auto");
    const auto coarse = pixel_offsets(crop_limit, 5);
    const auto fine = pixel_offsets(2, 1);
    for (const auto& edge : crop_edges) {
        list.add(edge.key, edge.label, "crop",
            "Positive trims this edge. Negative extends it. Pixels outside capture are black.", coarse, "0");
        list.add(edge.fine_key, edge.fine_label, "crop", "Add -2 to +2 output pixels to this edge.", fine, "0");
    }
    list.add("dshow_auto_crop", "Auto Crop", "crop",
        "Scan Once detects stable dark borders and keeps the result. Clear removes the detected viewport.",
        {{"idle","Ready"},{"scan","Scan Once"},{"clear","Clear Result"}}, "idle");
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
    list.add("dshow_reinitialize", "Reinitialize Capture", "capture", "Change this value in either direction to restart capture.",
             {{"a","A"},{"b","B"}}, "a");
    list.add("dshow_diagnostics", "Capture Diagnostics", "capture", "Write periodic sample and buffer counters to the log.",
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
    current.processing.reduce_flicker = read("dshow_reduce_flicker", "on") == "on";
    current.processing.extraction_edge_lock = read("dshow_extract_flicker_method", "adaptive") == "edge_lock";
    const auto filter = read("dshow_downscale_filter", "box");
    for (const auto& entry : downscale_filters) {
        if (filter == entry.key) current.processing.downscale_filter = entry.filter;
    }
    current.processing.downscale_reduce_flicker = read("dshow_downscale_reduce_flicker", "off") == "on";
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
    current.diagnostic = read("dshow_diagnostics", "off") == "on";
    return current;
}

void reset_option(const char* key, std::string& value) {
    if (value == "default") return;
    value = "default";
    set_option(key, "default");
}

void update() {
    auto next = read_settings();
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
    } else if (auto_crop == "scan" || auto_crop == "clear") {
        ++crop.revision;
        crop.action = auto_crop == "scan" ? CropAction::Detect : CropAction::Clear;
        if (crop.action == CropAction::Detect) message("Auto Crop: scanning for stable borders");
    }
    const bool changed = rebuild || next.processing.scan != settings.processing.scan ||
        next.processing.method != settings.processing.method || next.processing.order != settings.processing.order ||
        next.processing.reduce_flicker != settings.processing.reduce_flicker ||
        next.processing.extraction_edge_lock != settings.processing.extraction_edge_lock ||
        next.processing.downscale_filter != settings.processing.downscale_filter ||
        next.processing.downscale_reduce_flicker != settings.processing.downscale_reduce_flicker ||
        next.processing.matrix != settings.processing.matrix || next.processing.range != settings.processing.range ||
        crop.top != old_crop.top || crop.left != old_crop.left || crop.right != old_crop.right ||
        crop.bottom != old_crop.bottom || crop.revision != old_crop.revision ||
        next.dar != settings.dar || next.offset_ms != settings.offset_ms;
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
    publish_options(false);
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
    *info = {"DirectShow Capture", "0.3.0", "", false, false};
}
RETRO_API void retro_get_system_av_info(retro_system_av_info* info) { *info = av; }
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}
RETRO_API void retro_reset() { if (session) session->configure(settings, true); }
RETRO_API bool retro_load_game(const retro_game_info* game) {
    if (game) return false;
    auto pixel = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &pixel)) return false;
    try {
        if (catalog.video_devices.empty()) {
            load_catalog();
            if (!catalog.video_devices.empty()) publish_options();
        }
        av = {{320, 240, 720 + 2 * crop_limit, 576 + 2 * crop_limit, 4.0f / 3}, {60.0, 48000.0}};
        fraction = 0;
        settings = read_settings();
        reinitialize_value = read("dshow_reinitialize", "a") == "b";
        page_value = read("dshow_page", "1");
        next_diagnostics = {};
        last_status.clear();
        last_auto_crop_option = last_reset_crop_option = "idle";
        set_option("dshow_auto_crop", "idle");
        set_option("dshow_crop_reset", "idle");
        session = std::make_unique<Session>();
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
    if (!set_av(output.info)) output.frame.reset();
    switch (output.crop_result) {
    case CropResult::Detected: message("Auto Crop: detected viewport applied"); break;
    case CropResult::NoBorders: message("Auto Crop: no stable borders found"); break;
    case CropResult::Cleared: message("Auto Crop: detected viewport cleared"); break;
    case CropResult::Reset: message("Crop: all edges reset to 0"); break;
    case CropResult::None: break;
    }
    const auto w = av.geometry.base_width, h = av.geometry.base_height;
    if (video) {
        if (output.frame && output.frame->width == w && output.frame->height == h)
            video(output.frame->pixels.data(), w, h, w * sizeof(uint32_t));
        else {
            black.resize(size_t(w) * h, 0);
            video(black.data(), w, h, w * sizeof(uint32_t));
        }
    }
    if (output.info.audio_enabled) {
        fraction += av.timing.sample_rate / av.timing.fps;
        auto frames = size_t(fraction);
        fraction -= double(frames);
        session->audio(frames, settings.diagnostic, pcm);
        if (audio_batch && frames) audio_batch(pcm.data(), frames);
        else if (audio_sample)
            for (size_t i = 0; i < frames; ++i) audio_sample(pcm[2 * i], pcm[2 * i + 1]);
    }
    if (settings.diagnostic && Clock::now() >= next_diagnostics) {
        next_diagnostics = Clock::now() + std::chrono::seconds(5);
        log(RETRO_LOG_INFO, session->diagnostics());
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
