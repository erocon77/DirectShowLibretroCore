// SPDX-License-Identifier: GPL-3.0-or-later

#include "session.hpp"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace capture {
namespace {
using namespace std::chrono;
constexpr size_t max_incoming = 24;
constexpr auto presentation_lead = milliseconds(2);

bool same_info(const OutputInfo& a, const OutputInfo& b) {
    return a.width == b.width && a.height == b.height && a.fps == b.fps &&
           a.sample_rate == b.sample_rate && a.dar == b.dar && a.audio_enabled == b.audio_enabled &&
           a.max_width == b.max_width && a.max_height == b.max_height;
}
} // namespace

Session::Session() : worker_(&Session::work, this) {}

Session::~Session() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
        accepting_ = false;
    }
    wake_.notify_one();
    worker_.join();
}

void Session::clear_locked() {
    incoming_.clear();
    scheduled_.clear();
    latest_.reset();
    pcm_.clear();
    last_capture_ = {};
    last_due_ = {};
    audio_clock_start_ = {};
    last_audio_pull_ = {};
    frames_estimated_ = 0;
    cursor_ = 0;
    drift_ = 1.0;
    primed_ = false;
    gap_ = true;
    aligned_ = false;
    paired_ = false;
    audio_pts_ = video_pts_ = -1;
}

void Session::configure(Settings settings, bool rebuild) {
    std::lock_guard lock(mutex_);
    const bool restart = rebuild || (command_ && command_->rebuild);
    command_ = Command{std::move(settings), restart};
    if (restart) {
        accepting_ = false;
        clear_locked();
        status_ = "Configuring DirectShow capture";
    }
    wake_.notify_one();
}

void Session::push(bool audio, Sample&& sample) {
    auto now = Clock::now();
    std::lock_guard lock(mutex_);
    if (!accepting_ || stop_) return;
    if (incoming_.size() == max_incoming) {
        auto oldest = std::find_if(incoming_.begin(), incoming_.end(),
                                   [audio](const auto& item) { return item.audio == audio; });
        if (oldest == incoming_.end()) oldest = incoming_.begin();
        if (oldest->audio) ++overrun_;
        else ++video_drops_;
        incoming_.erase(oldest);
        sample.discontinuity = true;
    }
    incoming_.push_back({audio, std::move(sample), now});
    wake_.notify_one();
}

std::optional<Result> Session::take_result() {
    std::lock_guard lock(mutex_);
    return std::exchange(new_result_, std::nullopt);
}

void Session::set_status(std::string status) {
    std::lock_guard lock(mutex_);
    status_ = std::move(status);
}

void Session::mute_audio(Result& result, std::string error) {
    result.audio_error = std::move(error);
    result.audio = {};
    std::lock_guard lock(mutex_);
    pcm_.clear();
    audio_pts_ = -1;
    cursor_ = 0;
    primed_ = false;
    aligned_ = false;
    new_result_ = result;
}

Playback Session::playback() {
    std::lock_guard lock(mutex_);
    const auto now = Clock::now();
    const auto crop_result = std::exchange(crop_result_, CropResult::None);
    if (!gap_ && now - last_capture_ > timeout_) {
        clear_locked();
        status_ = "Capture timed out; waiting for a valid video sample";
    }
    if (status_ == "Waiting for input" && now - running_since_ > seconds(2))
        status_ = "No valid video sample has arrived";
    const auto deadline = now + presentation_lead;
    if (!scheduled_.empty() && scheduled_.front()->due <= deadline) {
        const auto late = paired_ ? now - duration_cast<Clock::duration>(duration<double>(1.0 / info_.fps)) : now;
        while (scheduled_.size() > 1 && scheduled_[1]->due <= late) {
            scheduled_.pop_front();
            ++video_drops_;
        }
        latest_ = std::move(scheduled_.front());
        scheduled_.pop_front();
        ++delivered_;
        age_ms_ = duration<double, std::milli>(now - latest_->received).count();
        video_pts_ = latest_->pts;
        return {info_, latest_, status_, crop_result};
    }
    if (latest_) ++repeated_;
    else ++black_;
    return {info_, latest_, status_, crop_result};
}

std::string Session::diagnostics() {
    std::lock_guard lock(mutex_);
    char stats[800];
    char av[48] = "unavailable";
    if (video_pts_ >= 0 && audio_pts_ >= 0)
        sprintf_s(av, "%.2f", (audio_pts_ - video_pts_) / 10000.0);
    sprintf_s(stats, "capture=%llu delivered=%llu dropped=%llu repeated=%llu black=%llu invalid=%llu "
        "discontinuities=%llu pending=%zu "
        "processing_ms=%.2f age_ms=%.2f pcm=%llu pcm_output=%llu pcm_peak=%d "
        "silence=%llu underrun=%llu overrun=%llu audio_resumes=%llu "
        "pcm_depth_ms=%.2f asrc=%.6f latest_pts_delta_ms=%s",
        captured_, delivered_, video_drops_, repeated_, black_, bad_, discontinuities_, scheduled_.size(),
        processing_ms_, age_ms_,
        pcm_received_, pcm_sent_, std::exchange(pcm_peak_, 0), pcm_silent_, underrun_, overrun_, audio_resumes_,
        pcm_.size() * 500.0 / sample_rate_, drift_, av);
    return stats;
}

void Session::audio(size_t frames, bool diagnostics, std::vector<int16_t>& output) {
    output.assign(frames * 2, 0);
    if (!frames) return;
    std::lock_guard lock(mutex_);
    const auto target = size_t(sample_rate_) * (30 + std::max(offset_ms_, 0)) / 1000;
    const auto startup = target + frames;
    const auto now = Clock::now();
    const auto pull_timeout = duration<double>(std::max(0.15, 4.0 * double(frames) / sample_rate_));
    if (last_audio_pull_ != Clock::time_point{} && now - last_audio_pull_ > pull_timeout) {
        // Capture remains live while the frontend pauses. Resume close to the live edge.
        const size_t keep = startup * 2;
        if (pcm_.size() > keep) pcm_.erase(pcm_.begin(), pcm_.end() - std::ptrdiff_t(keep));
        cursor_ = 0;
        primed_ = false;
        aligned_ = false;
        ++audio_resumes_;
    }
    last_audio_pull_ = now;
    if (!primed_) primed_ = !gap_ && latest_ && pcm_.size() / 2 >= startup;
    if (!primed_) { pcm_silent_ += frames; return; }

    if (!aligned_ && video_pts_ >= 0 && audio_pts_ >= 0) {
        const auto head = audio_pts_ - int64_t(double(pcm_.size() / 2) * 10000000.0 / sample_rate_);
        const auto wanted = video_pts_ - int64_t(offset_ms_) * 10000;
        const auto delta = wanted - head;
        if (delta < -150000 && delta > -1000000) {
            pcm_silent_ += frames;
            return;
        }
        if (delta > 150000 && delta < 1000000) {
            // Timestamp alignment must leave room for this callback and normal packet jitter.
            const auto available = pcm_.size() / 2;
            const auto safe_skip = available > startup ? available - startup : 0;
            size_t skip = std::min(safe_skip, size_t(delta * sample_rate_ / 10000000));
            while (skip--) { pcm_.pop_front(); pcm_.pop_front(); }
        }
        aligned_ = true;
    }

    // Only adjust the input clock when the bounded PCM ring is persistently off target.
    const auto depth_error = double(pcm_.size() / 2) - double(target) - double(frames) / 2;
    const auto control = audio_clock_start_ != Clock::time_point{} &&
        now - audio_clock_start_ > seconds(3) ? depth_error / sample_rate_ * 0.08 : 0.0;
    const auto ratio = std::clamp(drift_ + control, 0.995, 1.005);
    const auto effective_ratio = std::abs(ratio - 1.0) < 0.00012 ? 1.0 : ratio;

    size_t produced{};
    for (; produced < frames && pcm_.size() >= 2; ++produced) {
        const auto fraction = cursor_;
        for (size_t channel = 0; channel < 2; ++channel) {
            const auto a = pcm_[channel];
            const auto b = pcm_.size() >= 4 ? pcm_[2 + channel] : a;
            output[2 * produced + channel] = int16_t(std::lround(a + (b - a) * fraction));
        }
        cursor_ += effective_ratio;
        while (cursor_ >= 1.0 && pcm_.size() >= 2) {
            pcm_.pop_front();
            pcm_.pop_front();
            cursor_ -= 1.0;
        }
        if (pcm_.empty()) cursor_ = 0;
    }
    pcm_sent_ += produced;
    if (diagnostics) {
        for (size_t i = 0; i < produced * 2; ++i)
            pcm_peak_ = std::max(pcm_peak_, std::abs(int(output[i])));
    }
    if (produced < frames) {
        ++underrun_;
        pcm_silent_ += frames - produced;
        primed_ = false;
        aligned_ = false;
        cursor_ = 0;
    }
}

void Session::process_audio(const Result& result, const Settings& settings, Incoming& input) {
    const auto& format = result.audio;
    auto pcm = audio_pcm(format, input.sample);
    const size_t frames = pcm.size() / 2;
    if (!frames) return;
    std::lock_guard lock(mutex_);
    if ((command_ && command_->rebuild) || !accepting_) return;
    if (input.sample.discontinuity) {
        pcm_.clear();
        cursor_ = 0;
        primed_ = false;
        aligned_ = false;
        frames_estimated_ = 0;
        audio_clock_start_ = {};
    }
    if (audio_clock_start_ == Clock::time_point{}) audio_clock_start_ = input.received;
    const auto elapsed = duration<double>(input.received - audio_clock_start_).count();
    if (elapsed >= 5.0) {
        auto ratio = double(frames_estimated_) / elapsed / format.rate;
        if (ratio > 0.99 && ratio < 1.01) drift_ = std::clamp(drift_ * .8 + ratio * .2, 0.995, 1.005);
        else drift_ = 1.0;
        audio_clock_start_ = input.received;
        frames_estimated_ = 0;
    }
    frames_estimated_ += frames;
    pcm_received_ += frames;
    audio_pts_ = input.sample.end > input.sample.start ? input.sample.end :
        input.sample.start >= 0 ? input.sample.start + int64_t(frames * 10000000 / format.rate) : -1;
    const auto base_capacity = size_t(format.rate) * (120 + std::max(settings.offset_ms, 0)) / 1000;
    const auto startup_capacity = size_t(format.rate * (0.030 + 2.0 / std::max(1.0, info_.fps))) +
        size_t(format.rate) * std::max(settings.offset_ms, 0) / 1000;
    const auto capacity = std::max(base_capacity, startup_capacity) * 2;
    pcm_.insert(pcm_.end(), pcm.begin(), pcm.end());
    while (pcm_.size() > capacity) {
        pcm_.pop_front();
        pcm_.pop_front();
        ++overrun_;
        cursor_ = 0;
    }
}

void Session::process_video(Processor& processor, const Result& result, const Settings& settings, Incoming& input) {
    bool single{}, half{};
    {
        std::lock_guard lock(mutex_);
        if (input.sample.discontinuity) ++discontinuities_;
        if (gap_ || input.received - last_capture_ > timeout_ || input.sample.discontinuity) {
            processor.reset();
            if (!gap_ || input.sample.discontinuity) {
                scheduled_.clear();
                latest_.reset();
                pcm_.clear();
                primed_ = false;
                aligned_ = false;
                cursor_ = 0;
            }
            last_due_ = {};
        }
    }
    const auto begin = Clock::now();
    const auto& processing = settings.processing;
    auto video = result.video;
    if (processing.scan == "auto" && input.sample.parity >= 0)
        video.interlaced = true;
    Clock::duration period{};
    Clock::time_point due{};
    const auto publish = [&](const std::shared_ptr<Frame>* frames, size_t count,
                             size_t first_index, size_t total, Clock::time_point finish) {
        std::lock_guard lock(mutex_);
        if (command_ || !accepting_ || (first_index && gap_)) return false;
        if (!first_index) {
            auto info = output_info(video, result.audio, processing, settings.dar, result.catalog.analog,
                                    settings.capture.audio_mode != "disabled", single, half);
            apply_output_size(info, settings.dar, frames[0]->width, frames[0]->height);
            if (!same_info(info_, info)) {
                last_due_ = info_.fps == info.fps && latest_ ? latest_->due : Clock::time_point{};
                latest_.reset();
                scheduled_.clear();
                info_ = info;
            }
            period = duration_cast<Clock::duration>(duration<double>(1.0 / info.fps));
            const auto available = Clock::now() + milliseconds(std::max(-settings.offset_ms, 0));
            paired_ = total > 1;
            const bool pace_extraction = paired_ && processing.scan == "extract";
            const auto lead = duration_cast<Clock::duration>(presentation_lead);
            // A paired capture can arrive after its projected first-field slot.
            // In extraction mode, shift the pair together if the first field
            // missed that slot. Keep the phase through early capture bursts.
            due = available + (pace_extraction ? lead : Clock::duration{});
            if (paired_ && last_due_ != Clock::time_point{}) {
                const auto expected = last_due_ + period;
                const auto earliest = pace_extraction ? due : available - period;
                const auto latest = available + (pace_extraction ? period + period / 2 : period);
                if (expected >= earliest && expected <= latest)
                    due = expected;
            }
            last_capture_ = input.received;
            gap_ = false;
            status_ = "Capturing";
        }
        for (size_t index = 0; index < count; ++index) {
            const auto& frame = frames[index];
            if (frame->height != info_.height || frame->width != info_.width) {
                ++bad_;
                continue;
            }
            if (scheduled_.size() >= std::min<size_t>(140, size_t(info_.fps / 4) + 4)) {
                scheduled_.pop_front();
                ++video_drops_;
            }
            frame->due = due;
            scheduled_.push_back(frame);
            last_due_ = due;
            due += period;
        }
        if (first_index + count == total) {
            processing_ms_ = duration<double, std::milli>(finish - begin).count();
            ++captured_;
        }
        return true;
    };
    bool first_published{};
    const auto frames = processor.video(result.video, input.sample, processing, input.received, single, half,
        [&](const std::shared_ptr<Frame>& frame) { first_published = publish(&frame, 1, 0, 2, Clock::now()); });
    const auto finish = Clock::now();
    if (frames.empty()) {
        std::lock_guard lock(mutex_);
        if (!command_ && accepting_ && (!single || processing.method != "weave")) ++bad_;
        return;
    }
    const size_t first_index = first_published ? 1 : 0;
    publish(frames.data() + first_index, frames.size() - first_index, first_index, frames.size(), finish);
}

void Session::work() {
    const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(apartment)) {
        set_status("Cannot initialize COM for capture");
        return;
    }
    {
        Graph graph([this](bool audio, Sample&& sample) { push(audio, std::move(sample)); });
        Processor processor;
        Result result;
        Settings settings;
        auto last_event = Clock::now();
        for (;;) {
            std::optional<Command> command;
            std::optional<Incoming> input;
            {
                std::unique_lock lock(mutex_);
                wake_.wait_for(lock, milliseconds(20), [&] {
                    return stop_ || command_ || !incoming_.empty();
                });
                if (stop_) break;
                if (command_) command = std::exchange(command_, std::nullopt);
                else if (!incoming_.empty()) {
                    input = std::move(incoming_.front());
                    incoming_.pop_front();
                }
            }
            try {
                if (command) {
                    const auto& next = command->settings;
                    const auto& old = settings.processing;
                    const auto& updated = next.processing;
                    const bool reset = command->rebuild || old.scan != updated.scan ||
                        old.method != updated.method || old.order != updated.order ||
                        old.matrix != updated.matrix || old.range != updated.range ||
                        old.reduce_flicker != updated.reduce_flicker || settings.dar != next.dar ||
                        settings.offset_ms != next.offset_ms;
                    settings = std::move(command->settings);
                    if (reset) {
                        processor.reset(command->rebuild);
                        std::lock_guard lock(mutex_);
                        clear_locked();
                        offset_ms_ = settings.offset_ms;
                        info_.audio_enabled = settings.capture.audio_mode != "disabled";
                        accepting_ = !command->rebuild && result.running;
                    }
                    processor.configure_crop(settings.processing.crop, Clock::now());
                    if (command->rebuild) {
                        result = graph.open(settings.capture);
                        if (!result.running) graph.close();
                        std::lock_guard lock(mutex_);
                        if (command_ && command_->rebuild) continue;
                        new_result_ = result;
                        accepting_ = result.running;
                        running_since_ = Clock::now();
                        status_ = result.running ? "Waiting for input" : result.error;
                        sample_rate_ = result.audio.rate ? result.audio.rate : 48000;
                        timeout_ = milliseconds(std::max(250, int(4000 / std::max(1.0, result.video.fps))));
                        info_ = output_info(result.video, result.audio, settings.processing, settings.dar,
                                            result.catalog.analog, settings.capture.audio_mode != "disabled",
                                            result.video.one_field, false);
                    }
                } else if (input && result.running) {
                    if (input->audio && input->sample.type_changed) {
                        mute_audio(result, "Audio media type changed; audio muted until capture reinitializes");
                    } else if (input->sample.type_changed) {
                        result.running = false;
                        {
                            std::lock_guard lock(mutex_);
                            accepting_ = false;
                            clear_locked();
                            status_ = "Capture media type changed; reinitialize the capture";
                        }
                        graph.close();
                    } else if (input->audio) {
                        if (result.audio.rate) process_audio(result, settings, *input);
                    }
                    else process_video(processor, result, settings, *input);
                }
                auto now = Clock::now();
                if (const auto crop_result = processor.take_crop_result(now); crop_result != CropResult::None) {
                    std::lock_guard lock(mutex_);
                    crop_result_ = crop_result;
                }
                if (result.running && now - last_event >= milliseconds(100)) {
                    last_event = now;
                    auto audio_error = graph.audio_error();
                    if (!audio_error.empty()) mute_audio(result, "Audio muted: " + audio_error);
                    auto error = graph.error();
                    if (!error.empty()) {
                        result.running = false;
                        {
                            std::lock_guard lock(mutex_);
                            accepting_ = false;
                            clear_locked();
                            status_ = std::move(error);
                        }
                        graph.close();
                    }
                }
            } catch (const std::exception& error) {
                result.running = false;
                {
                    std::lock_guard lock(mutex_);
                    accepting_ = false;
                    clear_locked();
                    status_ = std::string("Capture failed: ") + error.what();
                }
                graph.close();
            }
        }
    }
    CoUninitialize();
}
} // namespace capture
