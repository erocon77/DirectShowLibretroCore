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
    flush_drops_ += scheduled_.size();
    scheduled_.clear();
    latest_.reset();
    pcm_.clear();
    last_capture_ = {};
    last_due_ = {};
    frame_sync_ = {};
    audio_clock_start_ = {};
    last_audio_pull_ = {};
    frames_estimated_ = 0;
    cursor_ = 0;
    drift_ = 1.0;
    primed_ = false;
    trim_pcm_ = false;
    gap_ = true;
    aligned_ = false;
    paired_ = false;
    audio_pts_ = video_pts_ = -1;
}

uint64_t Session::set_diagnostics(bool enabled) {
    auto generation = diagnostic_generation_.load(std::memory_order_relaxed);
    if (bool(generation & 1) != enabled)
        diagnostic_generation_.store(++generation, std::memory_order_relaxed);
    return generation;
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
        else { ++video_drops_; ++input_drops_; }
        incoming_.erase(oldest);
        sample.discontinuity = true;
    }
    incoming_.push_back({audio, std::move(sample), now});
    auto& pending = incoming_.back();
    if (pending.sample.diagnostic_generation) {
        pending.queued = Clock::now();
        pending.sample_id = ++sample_id_;
    }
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
    const auto rate_notice = std::exchange(rate_notice_, RateNotice::None);
    const auto sync_rejected = std::exchange(sync_rejected_, false);
    if (!gap_ && now - last_capture_ > timeout_) {
        clear_locked();
        status_ = "Capture timed out; waiting for a valid video sample";
    }
    if (status_ == "Waiting for input" && now - running_since_ > seconds(2))
        status_ = "No valid video sample has arrived";
    const auto deadline = now + presentation_lead;
    const auto previous_slot = frame_sync_.last_slot;
    const auto slot = sync_fps_ ? frame_sync_.slot(deadline, sync_fps_, sync_missed_) :
                                 std::optional<Clock::time_point>{deadline};
    const unsigned audio_slots = !sync_fps_ ? 1 : !slot ? 0 : previous_slot < 0 ? 1 :
        unsigned(std::min<int64_t>(2, frame_sync_.last_slot - previous_slot));
    const auto cutoff = slot.value_or(Clock::time_point{}) + (sync_fps_ ? microseconds(1) : microseconds(0));
    if (slot && !scheduled_.empty() && scheduled_.front().frame->due <= cutoff) {
        const auto late = paired_ ? now - duration_cast<Clock::duration>(duration<double>(1.0 / info_.fps)) : now;
        while (scheduled_.size() > 1) {
            if (sync_fps_) {
                if (scheduled_[1].frame->due > cutoff) break;
                drop_scheduled_locked(1, sync_drops_);
                continue;
            }
            const auto count = stale_prefix(pacing_, scheduled_.front().field, scheduled_.size(),
                scheduled_[1].frame->due <= late, scheduled_.size() > 2 && scheduled_[2].frame->due <= late);
            if (!count) break;
            drop_scheduled_locked(count, late_drops_);
        }
        auto timing = scheduled_.front().timing;
        if (timing.generation) timing.picked = now;
        latest_ = std::move(scheduled_.front().frame);
        scheduled_.pop_front();
        ++delivered_;
        age_ms_ = duration<double, std::milli>(now - latest_->received).count();
        video_pts_ = latest_->pts;
        return {info_, latest_, status_, crop_result, timing, rate_notice, rate_overridden_,
                sync_fps_ > 0, sync_rejected, audio_slots};
    }
    if (latest_) {
        ++repeated_;
        if (sync_fps_ && slot) ++sync_repeats_;
    } else ++black_;
    return {info_, latest_, status_, crop_result, {}, rate_notice, rate_overridden_,
            sync_fps_ > 0, sync_rejected, audio_slots};
}

void Session::reject_rate() {
    std::lock_guard lock(mutex_);
    reject_rate_ = true;
}

void Session::reject_sync() {
    std::lock_guard lock(mutex_);
    if (sync_disabled_) return;
    sync_disabled_ = sync_rejected_ = true;
    flush_drops_ += scheduled_.size();
    scheduled_.clear();
    latest_.reset();
    last_due_ = {};
    frame_sync_ = {};
    aligned_ = false;
}

void Session::drop_scheduled_locked(size_t count, uint64_t& reason) {
    scheduled_.erase(scheduled_.begin(), scheduled_.begin() + count);
    reason += count;
    video_drops_ += count;
}

std::string Session::diagnostics() {
    std::lock_guard lock(mutex_);
    char stats[1536];
    char av[48] = "unavailable";
    if (video_pts_ >= 0 && audio_pts_ >= 0)
        sprintf_s(av, "%.2f", (audio_pts_ - video_pts_) / 10000.0);
    sprintf_s(stats, "capture=%llu delivered=%llu dropped=%llu repeated=%llu black=%llu invalid=%llu "
        "discontinuities=%llu pending=%zu drop_input=%llu drop_late=%llu drop_capacity=%llu "
        "drop_burst=%llu flushed=%llu "
        "processing_ms=%.2f age_ms=%.2f pcm=%llu pcm_output=%llu pcm_peak=%d "
        "silence=%llu underrun=%llu overrun=%llu audio_resumes=%llu "
        "pcm_depth_ms=%.2f pcm_target_ms=%u asrc=%.6f latest_pts_delta_ms=%s "
        "negotiated_fps=%.5f input_fps=%.5f output_fps=%.5f pts_fps=%.5f pts_stable=%d "
        "arrival_fps=%.5f arrival_stable=%d pts_missing=%llu pts_invalid=%llu rate_gaps=%llu "
        "arrival_bursts=%llu rate_discontinuities=%llu "
        "sync_fps=%.5f sync_drops=%llu sync_repeats=%llu sync_missed=%llu",
        captured_, delivered_, video_drops_, repeated_, black_, bad_, discontinuities_, scheduled_.size(),
        input_drops_, late_drops_, capacity_drops_, burst_drops_, flush_drops_,
        processing_ms_, age_ms_,
        pcm_received_, pcm_sent_, std::exchange(pcm_peak_, 0), pcm_silent_, underrun_, overrun_, audio_resumes_,
        pcm_.size() * 500.0 / sample_rate_, audio_buffer_ms_ + std::max(offset_ms_, 0), drift_, av,
        negotiated_fps_, input_fps_, info_.fps, observed_rate_.pts.fps, int(observed_rate_.pts.stable),
        observed_rate_.arrival.fps, int(observed_rate_.arrival.stable), observed_rate_.missing_pts,
        observed_rate_.invalid_pts, observed_rate_.gaps, observed_rate_.bursts, observed_rate_.discontinuities,
        sync_fps_, sync_drops_, sync_repeats_, sync_missed_);
    return stats;
}

void Session::audio(size_t frames, bool diagnostics, std::vector<int16_t>& output, double* depth_ms) {
    output.assign(frames * 2, 0);
    if (!frames) return;
    std::lock_guard lock(mutex_);
    if (depth_ms) *depth_ms = pcm_.size() * 500.0 / sample_rate_;
    const auto plan = pcm_buffer_plan(sample_rate_, audio_buffer_ms_, offset_ms_, info_.fps, frames);
    const auto target = plan.target_frames;
    const auto startup = plan.startup_frames;
    const auto now = Clock::now();
    const auto pull_timeout = duration<double>(std::max(0.15, 4.0 * double(frames) / sample_rate_));
    const bool resumed = last_audio_pull_ != Clock::time_point{} && now - last_audio_pull_ > pull_timeout;
    const bool trim = std::exchange(trim_pcm_, false);
    if (resumed || trim) {
        // Capture remains live while the frontend pauses. Resume close to the live edge.
        const size_t keep = startup * 2;
        if (pcm_.size() > keep) pcm_.erase(pcm_.begin(), pcm_.end() - std::ptrdiff_t(keep));
        cursor_ = 0;
        primed_ = false;
        aligned_ = false;
        if (resumed) ++audio_resumes_;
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
    const auto capacity = pcm_buffer_plan(format.rate, settings.audio_buffer_ms, settings.offset_ms,
                                          info_.fps, 0).capacity_frames * 2;
    pcm_.insert(pcm_.end(), pcm.begin(), pcm.end());
    while (pcm_.size() > capacity) {
        pcm_.pop_front();
        pcm_.pop_front();
        ++overrun_;
        cursor_ = 0;
    }
}

void Session::process_video(Processor& processor, const Result& result, const Settings& settings, Incoming& input,
                            double input_fps) {
    bool single{}, half{};
    {
        std::lock_guard lock(mutex_);
        if (input.sample.discontinuity) ++discontinuities_;
        if (gap_ || input.received - last_capture_ > timeout_ || input.sample.discontinuity) {
            processor.reset();
            if (!gap_ || input.sample.discontinuity) {
                flush_drops_ += scheduled_.size();
                scheduled_.clear();
                latest_.reset();
                pcm_.clear();
                primed_ = false;
                aligned_ = false;
                cursor_ = 0;
            }
            last_due_ = {};
            frame_sync_ = {};
        }
    }
    const auto begin = Clock::now();
    const auto& processing = settings.processing;
    auto video = result.video;
    video.fps = input_fps;
    if (processing.scan == "auto" && input.sample.parity >= 0)
        video.interlaced = true;
    Clock::duration period{};
    Clock::time_point due{};
    bool rejected{};
    double source_fps{};
    const auto publish = [&](const std::shared_ptr<Frame>* frames, size_t count,
                             size_t first_index, size_t total, Clock::time_point finish) {
        std::lock_guard lock(mutex_);
        if ((command_ && (!first_index || command_->rebuild)) || !accepting_ || (first_index && gap_))
            return false;
        if (!first_index) {
            auto info = output_info(video, result.audio, processing, settings.dar, result.catalog.analog,
                                    settings.capture.audio_mode != "disabled", single, half);
            const auto& first = *frames[0];
            if (processing.scale.before_crop) {
                apply_scale_size(info, processing, settings.dar);
                apply_output_size(info, settings.dar, first.width, first.height);
            } else {
                apply_output_size(info, settings.dar,
                    first.before_scale_width ? first.before_scale_width : first.width,
                    first.before_scale_height ? first.before_scale_height : first.height);
                apply_scale_size(info, processing, settings.dar);
            }
            source_fps = info.fps;
            sync_fps_ = sync_disabled_ ? 0 : settings.target_fps;
            if (sync_fps_) info.fps = sync_fps_;
            if (!same_info(info_, info)) {
                last_due_ = info_.fps == info.fps && latest_ ? latest_->due : Clock::time_point{};
                latest_.reset();
                flush_drops_ += scheduled_.size();
                scheduled_.clear();
                frame_sync_ = {};
                info_ = info;
            }
            period = duration_cast<Clock::duration>(duration<double>(1.0 / source_fps));
            const auto available = Clock::now() + milliseconds(std::max(-settings.offset_ms, 0));
            paired_ = total > 1;
            last_capture_ = input.received;
            gap_ = false;
            status_ = "Capturing";
            if (!sync_fps_ && pacing_ == Pacing::Balanced) {
                due = balanced_due(available, last_due_, period, paired_, processing.scan == "extract");
            } else if (!sync_fps_) {
                due = paced_due(pacing_, available, last_due_, period);
                if (due == Clock::time_point{} || scheduled_.size() + total >
                    std::min<size_t>(140, size_t(info.fps / 4) + 4)) {
                    if (due == Clock::time_point{}) burst_drops_ += total;
                    else capacity_drops_ += total;
                    video_drops_ += total;
                    rejected = true;
                    return false;
                }
            }
        }
        const auto output_capacity = std::min<size_t>(140, size_t(std::max(info_.fps, source_fps) / 4) + 4);
        for (size_t index = 0; index < count; ++index) {
            const auto& frame = frames[index];
            if (frame->height != info_.height || frame->width != info_.width) {
                ++bad_;
                continue;
            }
            if ((sync_fps_ || pacing_ == Pacing::Balanced) && scheduled_.size() >= output_capacity)
                drop_scheduled_locked(1, capacity_drops_);
            const auto field = total == 1 ? FieldSlot::Single :
                (first_index + index == 0 ? FieldSlot::First : FieldSlot::Second);
            if (sync_fps_) {
                due = frame_sync_.presentation(frame->pts, input.received + period * (first_index + index),
                                               source_fps, sync_fps_, settings.offset_ms, settings.sync_buffered);
                due = std::max(due, last_due_);
                if (frame_sync_.slot_origin == Clock::time_point{}) frame_sync_.slot_origin = due;
            }
            frame->due = due;
            scheduled_.push_back({frame, field, {}});
            if (input.sample_id) {
                const auto& sample = input.sample;
                scheduled_.back().timing = {sample.diagnostic_generation, input.sample_id, field,
                    sample.sink_entry, sample.copy_begin, sample.copy_end, input.queued, input.dequeued,
                    begin, finish, Clock::now(), due, {}};
            }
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
    const auto frames = processor.video(video, input.sample, processing, input.received, single, half,
        [&](const std::shared_ptr<Frame>& frame) { first_published = publish(&frame, 1, 0, 2, Clock::now()); });
    const auto finish = Clock::now();
    if (rejected) return;
    if (frames.empty()) {
        std::lock_guard lock(mutex_);
        if (!command_ && accepting_ && (!single || processing.method != "weave")) ++bad_;
        return;
    }
    const size_t first_index = first_published ? 1 : 0;
    publish(frames.data() + first_index, frames.size() - first_index, first_index, frames.size(), finish);
}

CropResult Session::persist_crop(Processor& processor, const Result& result, const Settings& settings) {
    {
        std::lock_guard lock(mutex_);
        if (!accepting_ || gap_ || command_ || Clock::now() - last_capture_ > timeout_)
            return CropResult::NoCapture;
    }
    const auto geometry = processor.crop_geometry();
    if (!geometry.width || result.catalog.selected_video.empty()) return CropResult::NoCapture;
    const auto key = crop_profile_key(settings.profile, result, settings.processing, geometry);
    if (settings.processing.crop.action == CropAction::Save) {
        const auto viewport = processor.locked_crop();
        return viewport ? save_viewport(settings.profile, key, *viewport, geometry) : CropResult::NoViewport;
    }
    CropViewport viewport;
    const auto loaded = load_viewport(settings.profile, key, viewport, geometry);
    if (loaded != CropResult::Restored) return loaded;
    {
        std::lock_guard lock(mutex_);
        if (!accepting_ || gap_ || command_) return CropResult::NoCapture;
        if (!processor.restore_crop(viewport)) return CropResult::InvalidSavedViewport;
        flush_drops_ += scheduled_.size();
        scheduled_.clear();
        last_due_ = {};
    }
    return CropResult::Restored;
}

void Session::work() {
    const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(apartment)) {
        set_status("Cannot initialize COM for capture");
        return;
    }
    {
        Graph graph([this](bool audio, Sample&& sample) { push(audio, std::move(sample)); }, diagnostic_generation_);
        Processor processor;
        Result result;
        Settings settings;
        RateObserver observer;
        bool rate_observing{}, rate_locked{}, rate_warning{};
        double active_fps{};
        auto next_rate_report = Clock::time_point{};
        const auto install_rate = [&](double fps, RateNotice notice) {
            active_fps = fps;
            std::lock_guard lock(mutex_);
            input_fps_ = fps;
            rate_overridden_ = fps != negotiated_fps_;
            if (notice != RateNotice::None) rate_notice_ = notice;
        };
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
                    if (input->sample_id) input->dequeued = Clock::now();
                }
            }
            try {
                CropResult storage_result{};
                if (command) {
                    const auto& next = command->settings;
                    const auto& old = settings.processing;
                    const auto& updated = next.processing;
                    const bool viewport_changed = command->rebuild || old.scan != updated.scan ||
                        old.method != updated.method || old.order != updated.order ||
                        ((old.scale.before_crop || updated.scale.before_crop) && !(old.scale == updated.scale));
                    const bool reset = viewport_changed ||
                        old.matrix != updated.matrix || old.range != updated.range ||
                        !(old.color == updated.color) || !(old.scale == updated.scale) ||
                        old.flicker != updated.flicker || settings.dar != next.dar ||
                        settings.offset_ms != next.offset_ms;
                    const bool new_crop_command = old.crop.revision != updated.crop.revision;
                    const bool new_timing = command->rebuild || settings.rate_mode != next.rate_mode ||
                        (next.rate_mode == RateMode::Manual && settings.manual_fps != next.manual_fps);
                    const bool new_sync = command->rebuild || settings.target_fps != next.target_fps ||
                        settings.sync_buffered != next.sync_buffered;
                    settings = std::move(command->settings);
                    if (new_timing) {
                        observer = {};
                        rate_observing = rate_locked = rate_warning = false;
                        next_rate_report = {};
                    }
                    {
                        std::lock_guard lock(mutex_);
                        if (new_timing) {
                            observed_rate_ = {};
                            reject_rate_ = false;
                            rate_notice_ = RateNotice::None;
                        }
                        if (audio_buffer_ms_ != settings.audio_buffer_ms) {
                            trim_pcm_ = settings.audio_buffer_ms < audio_buffer_ms_;
                            audio_buffer_ms_ = settings.audio_buffer_ms;
                            primed_ = aligned_ = false;
                            cursor_ = 0;
                        }
                        if (new_sync || new_timing || (pacing_ != settings.pacing && !sync_fps_)) {
                            flush_drops_ += scheduled_.size();
                            scheduled_.clear();
                            last_due_ = {};
                            frame_sync_ = {};
                        }
                        pacing_ = settings.pacing;
                        if (new_sync) {
                            sync_disabled_ = sync_rejected_ = false;
                            aligned_ = false;
                        }
                    }
                    if (reset) {
                        processor.reset(viewport_changed);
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
                        negotiated_fps_ = result.video.fps;
                        active_fps = result.running && settings.rate_mode == RateMode::Manual ?
                            settings.manual_fps : negotiated_fps_;
                        input_fps_ = active_fps;
                        rate_overridden_ = input_fps_ != negotiated_fps_;
                        auto video = result.video;
                        video.fps = active_fps;
                        info_ = output_info(video, result.audio, settings.processing, settings.dar,
                                            result.catalog.analog, settings.capture.audio_mode != "disabled",
                                            result.video.one_field, false);
                        const auto& p = settings.processing;
                        apply_scale_size(info_, p, settings.dar);
                        sync_fps_ = result.running ? settings.target_fps : 0;
                        if (sync_fps_) info_.fps = sync_fps_;
                    } else if (new_timing && result.running) {
                        install_rate(settings.rate_mode == RateMode::Manual ? settings.manual_fps :
                                     result.video.fps, RateNotice::None);
                    }
                    const auto action = settings.processing.crop.action;
                    if (new_crop_command && (action == CropAction::Save || action == CropAction::Restore))
                        storage_result = persist_crop(processor, result, settings);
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
                    else {
                        bool rejected{};
                        if (settings.rate_mode != RateMode::Negotiated) {
                            std::lock_guard lock(mutex_);
                            rejected = std::exchange(reject_rate_, false) && rate_overridden_;
                            if (rejected) rate_locked = true;
                        }
                        if (rejected) install_rate(result.video.fps, RateNotice::Rejected);
                        const bool observe = settings.rate_mode != RateMode::Negotiated ||
                            (diagnostic_generation_.load(std::memory_order_relaxed) & 1);
                        if (observe && !rate_observing) {
                            observer = {};
                            next_rate_report = {};
                        }
                        rate_observing = observe;
                        if (observe) {
                            observer.sample(input->sample.start, input->received, input->sample.discontinuity,
                                            result.video.fps);
                            if (input->received >= next_rate_report) {
                                next_rate_report = input->received + seconds(1);
                                const auto [estimate, method] = observer.stable_rate();
                                {
                                    std::lock_guard lock(mutex_);
                                    observed_rate_ = observer.snapshot();
                                    if (settings.rate_mode == RateMode::Manual && estimate > 0 && !rate_warning &&
                                        !rate_locked && rate_differs(estimate, active_fps)) {
                                        rate_notice_ = RateNotice::Mismatch;
                                        rate_warning = true;
                                    }
                                }
                                if (settings.rate_mode == RateMode::Measured && estimate > 0 && !rate_locked) {
                                    rate_locked = true;
                                    const auto fps = rate_differs(estimate, result.video.fps) ? estimate : result.video.fps;
                                    install_rate(fps, method);
                                }
                            }
                        }
                        process_video(processor, result, settings, *input, active_fps);
                    }
                }
                auto now = Clock::now();
                const auto crop_result = processor.take_crop_result(now);
                if (storage_result != CropResult::None || crop_result != CropResult::None) {
                    std::lock_guard lock(mutex_);
                    crop_result_ = storage_result != CropResult::None ? storage_result : crop_result;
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
