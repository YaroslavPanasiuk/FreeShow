#include "look.h"
#include <algorithm>
#include <cmath>
#include <numbers>

// The matrices of the "Filter Effects" standard, as Chromium uses them.
ColourStep colourStep(const Filter& f) {
    const auto rows = [](std::array<double, 9> m, double offset = 0) {
        ColourStep s;
        for (int i = 0; i < 3; i++) s[i] = {(float)m[i * 3], (float)m[i * 3 + 1], (float)m[i * 3 + 2], (float)offset};
        return s;
    };
    const auto same = [&](double factor, double offset) { return rows({factor, 0, 0, 0, factor, 0, 0, 0, factor}, offset); };
    const double a = f.amount, part = std::clamp(a, 0.0, 1.0), rest = 1 - part;
    switch (f.effect) {
    case Effect::HueRotate: {
        const double c = std::cos(a * std::numbers::pi / 180), s = std::sin(a * std::numbers::pi / 180);
        return rows({0.213 + c * 0.787 - s * 0.213, 0.715 - c * 0.715 - s * 0.715, 0.072 - c * 0.072 + s * 0.928,
                     0.213 - c * 0.213 + s * 0.143, 0.715 + c * 0.285 + s * 0.140, 0.072 - c * 0.072 - s * 0.283,
                     0.213 - c * 0.213 - s * 0.787, 0.715 - c * 0.715 + s * 0.715, 0.072 + c * 0.928 + s * 0.072});
    }
    case Effect::Invert: return same(1 - 2 * part, part);
    case Effect::Brightness: return same(a, 0);
    case Effect::Contrast: return same(a, 0.5 - a / 2);
    case Effect::Grayscale:
        return rows({0.2126 + 0.7874 * rest, 0.7152 - 0.7152 * rest, 0.0722 - 0.0722 * rest,
                     0.2126 - 0.2126 * rest, 0.7152 + 0.2848 * rest, 0.0722 - 0.0722 * rest,
                     0.2126 - 0.2126 * rest, 0.7152 - 0.7152 * rest, 0.0722 + 0.9278 * rest});
    case Effect::Sepia:
        return rows({0.393 + 0.607 * rest, 0.769 - 0.769 * rest, 0.189 - 0.189 * rest,
                     0.349 - 0.349 * rest, 0.686 + 0.314 * rest, 0.168 - 0.168 * rest,
                     0.272 - 0.272 * rest, 0.534 - 0.534 * rest, 0.131 + 0.869 * rest});
    case Effect::Saturate:
        return rows({0.213 + 0.787 * a, 0.715 - 0.715 * a, 0.072 - 0.072 * a,
                     0.213 - 0.213 * a, 0.715 + 0.285 * a, 0.072 - 0.072 * a,
                     0.213 - 0.213 * a, 0.715 - 0.715 * a, 0.072 + 0.928 * a});
    default: return same(1, 0);
    }
}

Effects effectsOf(const std::vector<Filter>& filters) {
    Effects e;
    for (const Filter& f : filters) {
        if (f.effect == Effect::Opacity) e.opacity *= std::clamp(f.amount, 0.0, 1.0);
        else if (f.effect == Effect::Blur) e.blur = std::hypot(e.blur, f.amount);
        else (e.blur > 0 ? e.after : e.before).push_back(colourStep(f));
    }
    return e;
}
