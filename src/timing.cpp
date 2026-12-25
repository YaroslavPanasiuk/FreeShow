#include "timing.h"
#include <algorithm>
#include <cmath>

RefreshCount::Moment RefreshCount::take(int64_t steps, double when) {
    if (started) left += steps - 1;
    started = true;
    last += steps;
    return {last, at = when};
}

RefreshCount::Moment RefreshCount::reported(int64_t number, double when, double now, double hz) {
    // the refreshes that a covered window misses are not in there, and no picture becomes visible in the past
    const double past = (now - when) * hz;
    if (past > 1) number += (int64_t)std::ceil(past), when += std::ceil(past) / hz;
    // the number counts, unless it does not fit the time: Windows moves a window to another screen when its own goes away
    const double passed = (when - at) * hz;
    int64_t steps = number - theirs;
    if (!known || steps < 1 || std::abs(steps - passed) > 2) steps = std::max<int64_t>(1, std::llround(passed));
    known = true;
    theirs = number;
    return take(steps, when);
}

RefreshCount::Moment RefreshCount::estimated(double now, double hz) {
    known = false;
    const int64_t steps = std::max<int64_t>(1, std::llround((now - at) * hz));
    return take(steps, std::min(at + steps / hz, now + 3 / hz)); // never far ahead, also when pictures go out faster than the screen shows them
}

RefreshCount::Moment RefreshCount::without(double now, double hz) {
    known = false;
    started = true;
    const int64_t steps = std::max<int64_t>(0, std::llround((now - at) * hz));
    last += steps;
    at += steps / hz;
    return {last, now};
}

FrameClock::FrameClock(double clipFps, double refreshHz) : fps(clipFps), hz(refreshHz) {
    const double n = std::round(hz / fps);
    if (n >= 1 && std::abs(hz / fps / n - 1) < 0.005) perFrame = (int64_t)n;
    // a fast video: the same number of frames at every refresh
    const double m = std::round(fps / hz);
    several = !perFrame && m >= 2 && std::abs(fps / hz / m - 1) < 0.005;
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
    const double middle = lead ? lead->frames : home;
    const double most = lead ? std::clamp(0.97 - lead->spread - delay.spread, 0.0, 0.9) : 0.75;

    if (!perFrame) {
        if (lead) {
            // slowly, so that no frame is left out on the way
            if (!started) delay.frames = middle;
            const double off = middle - delay.frames, step = 0.002;
            if (std::abs(off) > most) delay.frames += std::clamp(off - std::copysign(most * 0.9, off), -step, step);
            // a little later, if the frame wanted first is then still there
            const double over = due - delay.frames + delay.spread - (double)first.value_or(INT64_MAX) - 1;
            if (!started && over >= 0 && std::abs(middle - delay.frames - over) < most) delay.frames += over + 1e-6;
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
        if (first && std::abs(due - (double)*first - middle) < most) anchorFrame = *first;
    }
    double error = due - (anchorFrame + (double)(refresh - anchorRefresh) / perFrame);
    if (std::abs(error) > 2) { // far off, for example after sleep
        anchorRefresh = refresh;
        anchorFrame = (int64_t)std::llround(due - middle);
        error = due - anchorFrame;
    } else if (error - middle > most) anchorFrame++, error--;
    else if (error - middle < -most) anchorFrame--, error++;
    delay.frames = error;
    if (lead) home = std::clamp(error, -1.0, 1.0);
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
