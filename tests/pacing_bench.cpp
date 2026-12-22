// Benchmarks FramePacer: verifies the sender loop can hold a 1000 Hz target.
// Build (x64 Native Tools prompt): cl /O2 /EHsc /std:c++17 /I..\Dependencies\include pacing_bench.cpp
#include "Pacing.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

static double filetime_to_ms(const FILETIME& ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return static_cast<double>(u.QuadPart) / 10000.0; // 100ns -> ms
}

int main(int argc, char** argv) {
    const int hz = argc > 1 ? std::atoi(argv[1]) : 1000;
    const double seconds = argc > 2 ? std::atof(argv[2]) : 5.0;
    if (hz <= 0 || seconds <= 0) {
        std::printf("usage: pacing_bench [hz] [seconds]\n");
        return 2;
    }

    TimerResolutionScope timerResolution(1);
    FramePacer pacer;
    pacer.set_rate(hz);
    pacer.reset();

    using Clock = std::chrono::steady_clock;
    const auto targetFrames = static_cast<size_t>(static_cast<double>(hz) * seconds);

    FILETIME createTime, exitTime, kernelStart, userStart, kernelEnd, userEnd;
    GetProcessTimes(GetCurrentProcess(), &createTime, &exitTime, &kernelStart, &userStart);

    std::vector<double> intervalsMs;
    intervalsMs.reserve(targetFrames);

    auto start = Clock::now();
    auto prev = start;
    size_t frames = 0;
    while (std::chrono::duration<double>(Clock::now() - start).count() < seconds) {
        auto now = Clock::now();
        if (frames > 0) {
            intervalsMs.push_back(std::chrono::duration<double, std::milli>(now - prev).count());
        }
        prev = now;
        ++frames;
        pacer.wait_next();
    }
    auto end = Clock::now();

    GetProcessTimes(GetCurrentProcess(), &createTime, &exitTime, &kernelEnd, &userEnd);

    const double elapsed = std::chrono::duration<double>(end - start).count();
    const double achieved = frames / elapsed;
    const double cpuMs = (filetime_to_ms(kernelEnd) - filetime_to_ms(kernelStart)) +
                         (filetime_to_ms(userEnd) - filetime_to_ms(userStart));

    std::sort(intervalsMs.begin(), intervalsMs.end());
    const auto pct = [&](double p) -> double {
        if (intervalsMs.empty()) return 0.0;
        size_t idx = static_cast<size_t>((intervalsMs.size() - 1) * p);
        return intervalsMs[idx];
    };
    const double mean = elapsed * 1000.0 / static_cast<double>(frames);

    std::printf("target=%d Hz  duration=%.2f s\n", hz, seconds);
    std::printf("frames=%zu  achieved=%.2f Hz  (%.3f ms/frame avg)\n", frames, achieved, mean);
    std::printf("interval jitter: p50=%.3f ms  p99=%.3f ms  max=%.3f ms  min=%.3f ms\n",
                pct(0.50), pct(0.99), intervalsMs.empty() ? 0.0 : intervalsMs.back(),
                intervalsMs.empty() ? 0.0 : intervalsMs.front());
    std::printf("pacer resyncs=%llu  cpu=%.1f%% of one core\n",
                static_cast<unsigned long long>(pacer.resync_count()),
                cpuMs / (elapsed * 1000.0) * 100.0);

    // Fail if we deviated more than 1.5% from the requested rate.
    const double tolerance = hz * 0.015;
    return (achieved >= hz - tolerance) ? 0 : 1;
}
