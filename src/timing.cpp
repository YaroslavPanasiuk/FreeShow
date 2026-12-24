#include "timing.h"
#include <algorithm>
#include <cmath>

FrameClock::FrameClock(double clipFps, double refreshHz) : fps(clipFps), hz(refreshHz) {
    const double n = std::round(hz / fps);
    if (n >= 1 && std::abs(hz / fps / n - 1) < 0.005) perFrame = (int64_t)n;
    // the frame that is nearest at the refresh stands for one refresh
    if (!perFrame) delay = {fps / hz / 2 - 0.5, fps / hz / 2};
}

int64_t FrameClock::frameFor(int64_t refresh, double seconds, const std::optional<Behind>& lead) {
    // single times are a few milliseconds off, counted refreshes are not
    const double measured = seconds - refresh / hz;
    if (!started || std::abs(measured - offset) > 0.05) offset = measured;
    else offset += (measured - offset) * 0.02;
    const double due = (refresh / hz + offset) * fps;

    // two screens show frames at most one apart while their delays differ by less than one
    const double middle = lead ? lead->frames : 0;
    const double most = lead ? std::clamp(0.97 - lead->spread - delay.spread, 0.0, 0.9) : 0.75;

    if (!perFrame) {
        if (lead) {
            // slowly, so that no frame is left out on the way
            const double off = middle - delay.frames, step = started ? 0.002 : 9;
            if (std::abs(off) > most) delay.frames += std::clamp(off - std::copysign(most * 0.9, off), -step, step);
        }
        const double at = due - delay.frames + delay.spread;
        const int64_t frame = (int64_t)std::floor(at);
        last = started ? std::max(last, frame) : frame;
        started = true;
        now = {fps, std::max(0.0, at - (double)last) / fps};
        return last;
    }

    if (!started) {
        started = true;
        anchorRefresh = refresh;
        anchorFrame = (int64_t)std::llround(due - middle);
    }
    double error = due - (anchorFrame + (double)(refresh - anchorRefresh) / perFrame);
    if (std::abs(error) > 2) { // far off, for example after sleep
        anchorRefresh = refresh;
        anchorFrame = (int64_t)std::llround(due - middle);
        error = due - anchorFrame;
    } else if (error - middle > most) anchorFrame++, error--;
    else if (error - middle < -most) anchorFrame--, error++;
    delay.frames = error;
    last = anchorFrame + (refresh - anchorRefresh) / perFrame;
    return last;
}

FramePick::FramePick(double f, double screenHz) : fps(f), hz(screenHz) {
    const double n = std::round(hz / fps);
    if (hz < fps * 1.005) every = 1; // a slower screen gives all it has
    else if (n >= 1 && std::abs(hz / fps / n - 1) < 0.005) every = (int64_t)n;
}

bool FramePick::due(int64_t refresh, double seconds, const Beat& video) {
    const double measured = seconds - refresh / hz;
    if (!started || std::abs(measured - offset) > 0.05) offset = measured;
    else offset += (measured - offset) * 0.02;
    const double t = refresh / hz + offset;
    if (!started) {
        started = true;
        last = refresh;
        grid = t;
        return true;
    }
    if (every) {
        if (refresh - last < every) return false;
        last += (refresh - last) / every * every;
        return true;
    }
    const double ratio = video.fps > fps ? video.fps / fps : video.fps ? fps / video.fps : 0;
    if (ratio >= 1 && std::abs(ratio / std::round(ratio) - 1) < 0.005) {
        // the first refresh after such a moment is as far from the change before as from the next
        const double step = 1 / std::max(fps, video.fps);
        const double spare = std::max(0.0, step - 1 / hz) / 2, best = t - video.since + spare;
        const double move = best - grid - std::round((best - grid) / step) * step;
        if (std::abs(move) > spare / 4) grid += move;
    }
    const int64_t n = (int64_t)std::floor((t - grid) * fps);
    if (n <= count && n > count - 3) return false;
    count = n;
    return true;
}
