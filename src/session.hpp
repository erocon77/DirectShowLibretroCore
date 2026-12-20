#pragma once

#include "processing.hpp"
#include "profile.hpp"
#include "timing.hpp"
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
    unsigned audio_buffer_ms{30};
    bool diagnostic{};
    Pacing pacing{Pacing::Balanced};
    RateMode rate_mode{RateMode::Negotiated};
    double manual_fps{30};
    double target_fps{};
    bool sync_buffered{true};
    bool custom_scale_width{}, custom_scale_height{};
    CropProfile profile;
};
struct Playback {
    OutputInfo info;
    std::shared_ptr<Frame> frame;
    std::string status;
    CropResult crop_result{};
    OutputTiming timing{};
    RateNotice rate_notice{};
    bool rate_overridden{};
    bool sync_active{};
    bool sync_rejected{};
    unsigned audio_slots{1};
};

class Session {
public:
    Session();
    ~Session();
    void configure(Settings settings, bool rebuild);
    std::optional<Result> take_result();
    Playback playback();
    std::string diagnostics();
    void audio(size_t frames, bool diagnostics, std::vector<int16_t>& output, double* depth_ms = nullptr);
    uint64_t set_diagnostics(bool enabled);
    void reject_rate();
    void reject_sync();
private:
    struct Incoming {
        bool audio;
        Sample sample;
        Clock::time_point received;
        Clock::time_point queued{}, dequeued{};
        uint64_t sample_id{};
    };
    struct Scheduled {
        std::shared_ptr<Frame> frame;
        FieldSlot field{};
        OutputTiming timing{};
    };
    struct Command { Settings settings; bool rebuild; };
    void work();
    void push(bool audio, Sample&& sample);
    void clear_locked();
    void drop_scheduled_locked(size_t count, uint64_t& reason);
    void mute_audio(Result& result, std::string error);
    CropResult persist_crop(Processor& processor, const Result& result, const Settings& settings);
    void process_video(Processor& processor, const Result& result, const Settings& settings, Incoming& input,
                       double input_fps);
    void process_audio(const Result& result, const Settings& settings, Incoming& input);
    void set_status(std::string status);

    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_{}, accepting_{};
    std::optional<Command> command_;
    std::optional<Result> new_result_;
    std::deque<Incoming> incoming_;
    std::deque<Scheduled> scheduled_;
    std::shared_ptr<Frame> latest_;
    std::deque<int16_t> pcm_;
    OutputInfo info_{320, 240, 60, 48000, 4.0f / 3, false};
    std::string status_{"Initializing capture"};
    CropResult crop_result_{};
    Clock::time_point last_capture_{}, running_since_{}, last_due_{}, audio_clock_start_{};
    Clock::time_point last_audio_pull_{};
    std::chrono::milliseconds timeout_{250};
    unsigned sample_rate_{48000};
    unsigned audio_buffer_ms_{30};
    int offset_ms_{};
    Pacing pacing_{};
    double negotiated_fps_{}, input_fps_{};
    double sync_fps_{};
    FrameSync frame_sync_;
    bool sync_disabled_{}, sync_rejected_{};
    uint64_t sync_drops_{}, sync_repeats_{}, sync_missed_{};
    RateSnapshot observed_rate_{};
    RateNotice rate_notice_{};
    bool reject_rate_{}, rate_overridden_{};
    std::atomic<uint64_t> diagnostic_generation_{};
    uint64_t sample_id_{}, input_drops_{}, late_drops_{}, capacity_drops_{}, burst_drops_{}, flush_drops_{};
    uint64_t captured_{}, delivered_{}, bad_{}, video_drops_{}, repeated_{}, black_{}, discontinuities_{},
             pcm_received_{}, pcm_sent_{}, pcm_silent_{}, underrun_{}, overrun_{}, frames_estimated_{},
             audio_resumes_{};
    int pcm_peak_{};
    double cursor_{}, drift_{1.0}, processing_ms_{}, age_ms_{};
    int64_t video_pts_{-1}, audio_pts_{-1};
    bool primed_{}, gap_{true}, aligned_{}, paired_{}, trim_pcm_{};
    std::thread worker_;
};
} // namespace capture
