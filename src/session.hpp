// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "processing.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

namespace capture {
struct Settings {
    Request capture;
    Processing processing;
    std::string dar;
    int offset_ms{};
    bool diagnostic{};
};
struct Playback {
    OutputInfo info;
    std::shared_ptr<Frame> frame;
    std::string status;
    CropResult crop_result{};
};

class Session {
public:
    Session();
    ~Session();
    void configure(Settings settings, bool rebuild);
    std::optional<Result> take_result();
    Playback playback();
    std::string diagnostics();
    void audio(size_t frames, bool diagnostics, std::vector<int16_t>& output);
private:
    struct Incoming {
        bool audio;
        Sample sample;
        Clock::time_point received;
    };
    struct Command { Settings settings; bool rebuild; };
    void work();
    void push(bool audio, Sample&& sample);
    void clear_locked();
    void mute_audio(Result& result, std::string error);
    void process_video(Processor& processor, const Result& result, const Settings& settings, Incoming& input);
    void process_audio(const Result& result, const Settings& settings, Incoming& input);
    void set_status(std::string status);

    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_{}, accepting_{};
    std::optional<Command> command_;
    std::optional<Result> new_result_;
    std::deque<Incoming> incoming_;
    std::deque<std::shared_ptr<Frame>> scheduled_;
    std::shared_ptr<Frame> latest_;
    std::deque<int16_t> pcm_;
    OutputInfo info_{320, 240, 60, 48000, 4.0f / 3, false};
    std::string status_{"Initializing capture"};
    CropResult crop_result_{};
    Clock::time_point last_capture_{}, running_since_{}, last_due_{}, audio_clock_start_{};
    Clock::time_point last_audio_pull_{};
    std::chrono::milliseconds timeout_{250};
    unsigned sample_rate_{48000};
    int offset_ms_{};
    uint64_t captured_{}, delivered_{}, bad_{}, video_drops_{}, repeated_{}, black_{}, discontinuities_{},
             pcm_received_{}, pcm_sent_{}, pcm_silent_{}, underrun_{}, overrun_{}, frames_estimated_{},
             audio_resumes_{};
    int pcm_peak_{};
    double cursor_{}, drift_{1.0}, processing_ms_{}, age_ms_{};
    int64_t video_pts_{-1}, audio_pts_{-1};
    bool primed_{}, gap_{true}, aligned_{}, paired_{};
    std::thread worker_;
};
} // namespace capture
