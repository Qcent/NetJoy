/*

Copyright (c) 2025 Dave Quinn <qcent@yahoo.com>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

*/
#pragma once

// High resolution frame pacing helpers for the sender main loop.
//
// The old limiter used Sleep(1000/fps - average_frame_time), which on Windows
// has a default timer granularity of ~15.6 ms and drifts because it is based on
// a running average instead of absolute deadlines. At 1000 Hz that made it
// impossible to hold a stable rate.
//
// TimerResolutionScope raises the system timer resolution to 1 ms for the
// lifetime of the application (needed for any plain Sleep() on the hot path).
// FramePacer uses a high resolution waitable timer for the bulk of the period
// and only busy-waits the final few hundred microseconds.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <chrono>
#include <cstdint>

#pragma comment(lib, "winmm.lib")

class TimerResolutionScope {
public:
    explicit TimerResolutionScope(UINT periodMs = 1) {
        if (timeBeginPeriod(periodMs) == TIMERR_NOERROR) {
            period_ = periodMs;
        }
    }
    ~TimerResolutionScope() {
        if (period_ != 0) timeEndPeriod(period_);
    }
    TimerResolutionScope(const TimerResolutionScope&) = delete;
    TimerResolutionScope& operator=(const TimerResolutionScope&) = delete;

private:
    UINT period_ = 0;
};

class FramePacer {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    FramePacer() {
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (timer_ == nullptr) {
            // Older Windows: fall back to a regular waitable timer. Accuracy then
            // depends on the 1 ms timer resolution set by TimerResolutionScope.
            timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        }
    }
    ~FramePacer() {
        if (timer_ != nullptr) CloseHandle(timer_);
    }
    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;

    // Target rate in Hz. Values <= 0 disable pacing (loop runs unthrottled).
    void set_rate(int hz) { rate_hz_ = (hz > 0) ? hz : 0; }
    int rate() const { return rate_hz_; }

    // Call at the start of a connection so the first wait_next() only sleeps one period.
    void reset() { started_ = false; }

    // Blocks until the next frame deadline. First call after reset() waits one
    // full period. Absolute deadlines are used so late wakeups do not accumulate
    // into drift.
    void wait_next() {
        if (rate_hz_ <= 0) return;

        const auto period = std::chrono::nanoseconds(1000000000LL / rate_hz_);
        auto now = Clock::now();

        if (!started_) {
            started_ = true;
            next_deadline_ = now + period;
        }
        else {
            next_deadline_ += period;
        }

        // If we fell far behind (e.g. blocked on I/O or suspended), resync instead
        // of bursting catch-up frames.
        if (now > next_deadline_ + std::chrono::milliseconds(20)) {
            ++resyncs_;
            next_deadline_ = now; // next call will schedule one clean period from now
            return;
        }

        // High resolution timer for the bulk of the wait, then spin the last
        // fraction of a millisecond for deterministic wakeups.
        constexpr auto spin_margin = std::chrono::microseconds(250);
        const TimePoint wake_at = next_deadline_ - spin_margin;
        if (timer_ != nullptr && wake_at > now) {
            const auto remainingNs = std::chrono::duration_cast<std::chrono::nanoseconds>(wake_at - now).count();
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(remainingNs / 100 > 0 ? remainingNs / 100 : 1); // 100 ns units
            if (SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(timer_, INFINITE);
            }
        }

        now = Clock::now();
        while (now < next_deadline_) {
            YieldProcessor();
            now = Clock::now();
        }
    }

    uint64_t resync_count() const { return resyncs_; }

private:
    HANDLE timer_ = nullptr;
    int rate_hz_ = 0;
    bool started_ = false;
    uint64_t resyncs_ = 0;
    TimePoint next_deadline_{};
};
