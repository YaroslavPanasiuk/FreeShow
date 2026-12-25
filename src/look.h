#pragma once
#include <array>
#include <vector>

// How FreeShow wants a video to look: the settings of its media editor. No graphics code.

enum class Fit { Contain, Cover, Fill, Blur }; // Blur: whole, with a blurred copy in the bars
enum class Effect { HueRotate, Invert, Grayscale, Sepia, Brightness, Contrast, Saturate, Opacity, Blur };
// as the CSS filter with this name; degrees for the hue, pixels of the output for the blur
struct Filter {
    Effect effect;
    double amount;
    bool operator==(const Filter&) const = default;
};
struct Look {
    Fit fit = Fit::Contain;
    bool flipX = false, flipY = false;
    double at = 0.5; // of a cut picture: 0 shows its start, 1 its end
    double behindBlur = 6, behindOpacity = 0.3;
    std::vector<Filter> filters; // in this order, at most MOST
    static constexpr size_t MOST = 12;
    bool operator==(const Look&) const = default;
};

// each row: factors for red, green, blue and an offset; the result is limited to 0 to 1
using ColourStep = std::array<std::array<float, 4>, 3>;
ColourStep colourStep(const Filter& f);

// The same filters in the order they are drawn. Several blurs count as one, at the place of the first.
struct Effects {
    std::vector<ColourStep> before, after; // the blur
    double blur = 0, opacity = 1;
};
Effects effectsOf(const std::vector<Filter>& filters);
