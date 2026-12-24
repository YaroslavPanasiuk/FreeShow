#include "timing.h"
#include <algorithm>
#include <cmath>

FrameClock::FrameClock(double clipFps, double refreshHz) : fps(clipFps), hz(refreshHz) {
    const double n = std::round(hz / fps);
    if (n >= 1 && std::abs(hz / fps / n - 1) < 0.005) perFrame = (int64_t)n;
}

int64_t FrameClock::frameFor(int64_t refresh, double seconds) {
    // single times are a few milliseconds off, counted refreshes are not
    const double measured = seconds - refresh / hz;
    if (!started || std::abs(measured - offset) > 0.05) offset = measured;
    else offset += (measured - offset) * 0.02;
    const double due = (refresh / hz + offset) * fps;

    if (!perFrame) {
        const int64_t frame = (int64_t)std::floor(due + 0.5);
        last = started ? std::max(last, frame) : frame;
        started = true;
        return last;
    }

    if (!started) {
        started = true;
        anchorRefresh = refresh;
        anchorFrame = (int64_t)std::llround(due);
    }
    const double error = due - (anchorFrame + (double)(refresh - anchorRefresh) / perFrame);
    if (std::abs(error) > 2) { // far off, for example after sleep
        anchorRefresh = refresh;
        anchorFrame = (int64_t)std::llround(due);
    } else if (error > 0.75) anchorFrame++;
    else if (error < -0.75) anchorFrame--;
    last = anchorFrame + (refresh - anchorRefresh) / perFrame;
    return last;
}
