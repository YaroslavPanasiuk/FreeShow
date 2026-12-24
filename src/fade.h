#pragma once
#include <algorithm>
#include <cmath>
#include <deque>

// Turns the opacity FreeShow's page reports about 50 times a second into an even curve. The reports arrive a little early or late,
// but carry the time they were made at, so the curve is shown a fixed moment later.
class Fade {
  public:
    static constexpr double DELAY = 0.06;    // seconds: longer than the gaps between reports
    static constexpr double LONG_GAP = 0.15; // no curve across it: that was a cut

    explicit Fade(double alpha) : last(alpha) {}

    // atMs: the page's clock; now: the time of the refresh being prepared
    void set(double atMs, double alpha, double now) {
        const double at = atMs / 1000, offset = now - at;
        // the quickest report tells how the two clocks differ, unless one of them stood still
        if (!known || offset < quickest || offset > quickest + 0.25) quickest = offset;
        if (!known || std::abs(quickest - used) > 0.25) used = quickest;
        known = true;
        if (!points.empty() && at <= points.back().at) points.back().alpha = alpha;
        else points.push_back({at, alpha});
    }

    double value(double now) {
        if (!known) return last;
        // a quicker report during a fade must not show as a step
        const double most = std::clamp(now - before, 0.0, 0.1) * 0.05;
        used += std::clamp(quickest - used, -most, most);
        before = now;
        const double t = now - used - DELAY;
        while (!points.empty() && points.front().at <= t) {
            last = points.front().alpha;
            lastAt = points.front().at;
            points.pop_front();
        }
        if (points.empty() || points.front().at - lastAt > LONG_GAP) return last;
        return last + (points.front().alpha - last) * std::clamp((t - lastAt) / (points.front().at - lastAt), 0.0, 1.0);
    }

  private:
    struct Point {
        double at, alpha;
    };
    std::deque<Point> points;
    double last, lastAt = -1e9, quickest = 0, used = 0, before = 0;
    bool known = false;
};
