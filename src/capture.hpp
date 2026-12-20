#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace capture {
using Clock = std::chrono::steady_clock;
inline std::string stable_id(std::string_view value) {
    uint64_t id = 14695981039346656037ull;
    for (unsigned char byte : value) id = (id ^ byte) * 1099511628211ull;
    std::string output(16, '0');
    for (auto it = output.rbegin(); it != output.rend(); ++it, id >>= 4)
        *it = "0123456789abcdef"[id & 15];
    return output;
}
enum class Pixel { Yuy2, Uyvy, Nv12, Bgr24, Bgr32, Mjpeg };

struct VideoFormat {
    unsigned width{}, height{}, pitch{};
    Pixel pixel{};
    bool bottom_up{}, interlaced{}, one_field{};
    int first_parity{-1};
    double fps{}, dar{};
    int matrix{}, range{};
};

struct AudioFormat {
    unsigned rate{}, bits{}, valid_bits{}, channels{}, align{};
    bool floating{};
};

struct Sample {
    std::vector<uint8_t> data;
    int64_t start{-1}, end{-1};
    int parity{-1}, first_parity{-1};
    bool repeat{}, discontinuity{}, type_changed{};
    uint64_t diagnostic_generation{};
    Clock::time_point sink_entry{}, copy_begin{}, copy_end{};
};

struct Choice {
    std::string id, label;
};
struct Catalog {
    std::vector<Choice> video_devices, audio_devices, video_inputs, standards;
    std::vector<Choice> video_formats, audio_inputs, audio_formats;
    std::string selected_video, selected_audio, selected_input, selected_standard;
    std::string selected_video_format, selected_audio_input, selected_audio_format;
    bool analog{};
};
struct Request {
    std::string video, input, standard, video_format;
    std::string audio_mode, audio, audio_input, audio_format;
};
struct Result {
    Catalog catalog;
    VideoFormat video;
    AudioFormat audio;
    std::string error, audio_error;
    bool running{};
};

class Graph {
public:
    using Receiver = std::function<void(bool, Sample&&)>;
    Graph(Receiver receiver, const std::atomic<uint64_t>& diagnostic_generation);
    ~Graph();
    Graph(const Graph&) = delete;
    Graph& operator=(const Graph&) = delete;
    Result open(const Request& request);
    std::string error();
    std::string audio_error();
    void close();
private:
    struct Impl;
    Impl* impl_;
};
std::string pixel_name(Pixel pixel);
} // namespace capture
