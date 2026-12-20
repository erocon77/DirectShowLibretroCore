// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "capture.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace capture {
enum class Pacing { Balanced, LowLatency, Smooth };
enum class RateMode { Negotiated, Measured, Manual };
enum class RateNotice { None, Pts, Arrival, Mismatch, Rejected };

struct FrameSync {
    using Seconds = std::chrono::duration<double>;
    Clock::time_point source_origin{}, slot_origin{};
    int64_t pts_origin{-1}, previous_pts{-1}, last_slot{-1};

    Clock::time_point presentation(int64_t pts, Clock::time_point arrival,
                                   double source_fps, double target_fps, int offset_ms,
                                   bool buffered) {
        auto content = arrival;
        if (pts >= 0) {
            if (pts_origin < 0 || pts <= previous_pts) {
                pts_origin = pts;
                source_origin = arrival;
            }
            content = source_origin + std::chrono::duration_cast<Clock::duration>(
                Seconds(double(pts - pts_origin) / 10000000));
            const auto error = Seconds(arrival - content).count();
            const double bound = 1.0 / source_fps;
            if (std::abs(error) > 2 * bound) {
                source_origin = content = arrival;
                pts_origin = pts;
            } else if (std::abs(error) > bound * 0.4) {
                // Track slow clock drift without adopting USB delivery jitter.
                const auto step = std::chrono::duration_cast<Clock::duration>(
                    Seconds(std::clamp(error * 0.02, -0.00025, 0.00025)));
                source_origin += step;
                content += step;
            }
        } else {
            pts_origin = -1;
        }
        previous_pts = pts;
        return content + std::chrono::duration_cast<Clock::duration>(
            Seconds((buffered ? 1.0 / target_fps : 0.0) + std::max(0, -offset_ms) / 1000.0));
    }

    std::optional<Clock::time_point> slot(Clock::time_point deadline, double fps, uint64_t& missed) {
        if (slot_origin == Clock::time_point{} || deadline < slot_origin) return std::nullopt;
        const double units = Seconds(deadline - slot_origin).count() * fps;
        const auto index = int64_t(std::floor(units + 1e-7));
        if (index <= last_slot) return std::nullopt;
        if (last_slot >= 0) missed += uint64_t(index - last_slot - 1);
        last_slot = index;
        return slot_origin + std::chrono::duration_cast<Clock::duration>(Seconds(index / fps));
    }
};
constexpr struct RateChoice { const char* key; const char* label; double fps; } capture_rates[] = {
    {"23_976", "23.976", 24000.0 / 1001}, {"24", "24", 24}, {"25", "25", 25},
    {"29_97", "29.97", 30000.0 / 1001}, {"30", "30", 30}, {"35", "35", 35},
    {"47_952", "47.952", 48000.0 / 1001}, {"48", "48", 48}, {"50", "50", 50},
    {"59_94", "59.94", 60000.0 / 1001}, {"60", "60", 60}, {"70", "70", 70},
    {"100", "100", 100}, {"119_88", "119.88", 120000.0 / 1001}, {"120", "120", 120},
};

struct PcmBufferPlan {
    size_t target_frames{}, startup_frames{}, capacity_frames{};
};

inline PcmBufferPlan pcm_buffer_plan(unsigned rate, unsigned target_ms, int offset_ms,
                                     double fps, size_t callback_frames) {
    const auto offset = size_t(rate) * std::max(0, offset_ms) / 1000;
    const auto target = size_t(rate) * (target_ms + std::max(0, offset_ms)) / 1000;
    const auto reserve = size_t(rate * (target_ms / 1000.0 + 2.0 / std::max(1.0, fps))) + offset;
    const auto capacity = size_t(rate) * (std::max(120u, target_ms) + std::max(0, offset_ms)) / 1000;
    return {target, target + callback_frames, std::max(capacity, reserve)};
}

struct ObservedRate { double fps{}; bool stable{}; };
struct RateSnapshot {
    ObservedRate pts, arrival;
    uint64_t missing_pts{}, invalid_pts{}, gaps{}, bursts{}, discontinuities{};
};

inline bool rate_differs(double a, double b) {
    return std::abs(a - b) > std::max(0.010, b * 0.0005);
}

class RateObserver {
public:
    void sample(int64_t pts, Clock::time_point received, bool discontinuity, double negotiated_fps) {
        if (discontinuity) {
            reset_windows();
            ++discontinuities_;
        }
        if (pts < 0) ++missing_pts_;
        if (previous_arrival_ != Clock::time_point{}) {
            const double arrival_delta = std::chrono::duration<double>(received - previous_arrival_).count();
            const bool valid_pts = pts >= 0 && previous_pts_ >= 0;
            const double pts_delta = valid_pts ? double(pts - previous_pts_) / 10000000.0 : 0.0;
            const bool plausible_pts = pts_delta >= 1.0 / 145.0 && pts_delta <= 1.0 / 10.0;
            const bool pts_gap = valid_pts && period_ > 0 && pts_delta > 1.55 * period_;
            const auto reference_period = period_ > 0 ? period_ : negotiated_fps > 0 ? 1.0 / negotiated_fps : 0;
            const bool arrival_gap = arrival_delta > std::max(0.25, reference_period * 4);
            if (pts_gap || arrival_gap) {
                ++gaps_;
                pts_.clear();
                arrival_.clear();
                if (++period_outliers_ == 3 || arrival_gap) period_ = 0;
            } else {
                if (valid_pts && !plausible_pts) ++invalid_pts_;
                if (valid_pts && plausible_pts && (!period_ || pts_delta >= 0.55 * period_)) {
                    period_ = period_ ? period_ * 0.95 + pts_delta * 0.05 : pts_delta;
                    period_outliers_ = 0;
                    if (pts_.add(pts_delta)) last_pts_block_ = received;
                } else {
                    if (valid_pts && plausible_pts && ++period_outliers_ == 3) period_ = 0;
                    pts_.clear();
                }
                if (arrival_delta >= 0 && arrival_delta < 0.35 * reference_period) ++bursts_;
                if (arrival_delta >= 0) arrival_.add(arrival_delta);
                else arrival_.clear();
            }
        }
        previous_pts_ = pts;
        previous_arrival_ = received;
    }

    RateSnapshot snapshot() const {
        return {pts_.observed(), arrival_.observed(), missing_pts_, invalid_pts_, gaps_, bursts_, discontinuities_};
    }

    std::pair<double, RateNotice> stable_rate() const {
        const auto pts = pts_.observed();
        const auto arrival = arrival_.observed();
        if (pts.stable && arrival.fps > 0 && std::abs(pts.fps - arrival.fps) <= pts.fps * 0.002)
            return {rounded_rate(pts.fps), RateNotice::Pts};
        const bool no_recent_pts = last_pts_block_ == Clock::time_point{} ||
            previous_arrival_ - last_pts_block_ >= std::chrono::seconds(40);
        if (no_recent_pts && arrival.stable && arrival_.completed >= 8)
            return {rounded_rate(arrival.fps), RateNotice::Arrival};
        return {};
    }

private:
    struct Windows {
        struct Block { double seconds{}; unsigned intervals{}; };
        std::array<Block, 4> blocks{};
        Block current;
        size_t completed{};
        bool add(double interval) {
            current.seconds += interval;
            ++current.intervals;
            if (current.seconds >= 5.0) {
                blocks[completed++ % blocks.size()] = current;
                current = {};
                return true;
            }
            return false;
        }
        void clear() { *this = {}; }
        ObservedRate observed() const {
            if (!completed) return {};
            double seconds{}, lo = 1000, hi{};
            unsigned intervals{};
            for (const auto& block : blocks) {
                if (!block.intervals) continue;
                seconds += block.seconds;
                intervals += block.intervals;
                const double fps = block.intervals / block.seconds;
                lo = std::min(lo, fps);
                hi = std::max(hi, fps);
            }
            const double fps = intervals / seconds;
            return {fps, completed >= blocks.size() && fps >= 15 && fps <= 120.01 &&
                hi - lo <= std::max(0.02, fps * 0.00055)};
        }
    };
    void reset_windows() {
        pts_.clear();
        arrival_.clear();
        previous_pts_ = -1;
        previous_arrival_ = {};
        last_pts_block_ = {};
        period_ = 0;
        period_outliers_ = 0;
    }
    static double rounded_rate(double rate) {
        for (const auto& choice : capture_rates)
            if (std::abs(rate - choice.fps) < 0.009) return choice.fps;
        return std::round(rate * 1000) / 1000;
    }
    Windows pts_, arrival_;
    Clock::time_point previous_arrival_{}, last_pts_block_{};
    int64_t previous_pts_{-1};
    double period_{};
    unsigned period_outliers_{};
    uint64_t missing_pts_{}, invalid_pts_{}, gaps_{}, bursts_{}, discontinuities_{};
};
enum class FieldSlot { Single, First, Second };
constexpr auto presentation_lead = std::chrono::milliseconds(2);

inline size_t stale_prefix(Pacing policy, FieldSlot first, size_t pending,
                           bool second_late, bool third_late) {
    if (policy == Pacing::Balanced || first == FieldSlot::Single)
        return pending > 1 && second_late ? 1 : 0;
    if (first == FieldSlot::First)
        return pending > 2 && second_late && third_late ? 2 : 0;
    return 0;
}

inline Clock::time_point balanced_due(Clock::time_point available, Clock::time_point previous,
                                     Clock::duration period, bool paired, bool extraction) {
    const bool pace_extraction = paired && extraction;
    const auto start = pace_extraction ? available + presentation_lead : available;
    const auto expected = previous + period;
    const auto earliest = pace_extraction ? start : available - period;
    const auto latest = available + (pace_extraction ? period + period / 2 : period);
    return paired && previous != Clock::time_point{} && expected >= earliest && expected <= latest
        ? expected : start;
}

// A zero time point rejects a whole sample before either field is published.
inline Clock::time_point paced_due(Pacing policy, Clock::time_point available,
                                   Clock::time_point previous, Clock::duration period) {
    const bool smooth = policy == Pacing::Smooth;
    const auto seed = available + (smooth ? period + presentation_lead : Clock::duration{});
    const auto earliest = smooth ? available + presentation_lead : available - period / 2;
    const auto latest = available + (smooth ? period * 2 + presentation_lead : period);
    if (previous == Clock::time_point{}) return seed;
    const auto expected = previous + period;
    if (expected > latest) return {};
    return expected >= earliest ? expected : seed;
}

struct OutputTiming {
    uint64_t generation{}, sample_id{};
    FieldSlot field{};
    Clock::time_point entry{}, copy_begin{}, copy_end{}, queued{}, dequeued{}, begin{}, finish{}, published{}, due{}, picked{};
};

struct TimingStatistics {
    size_t count{};
    double mean{}, p50{}, p95{}, p99{};
};

class TimingBucket {
public:
    void add(double value) {
        values_[next_] = value;
        next_ = (next_ + 1) % values_.size();
        count_ = std::min(count_ + 1, values_.size());
    }

    TimingStatistics take() {
        if (!count_) return {};
        auto end = values_.begin() + count_;
        double sum{};
        for (auto it = values_.begin(); it != end; ++it) sum += *it;
        std::sort(values_.begin(), end);
        const auto percentile = [&](size_t pct) { return values_[(count_ * pct + 99) / 100 - 1]; };
        const TimingStatistics result{count_, sum / count_, percentile(50), percentile(95), percentile(99)};
        clear();
        return result;
    }

    void clear() { next_ = count_ = 0; }

private:
    std::array<double, 1024> values_{};
    size_t next_{}, count_{};
};
} // namespace capture
