#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The messages of version 1: one JSON object per line. No graphics code.
struct Hello {
    int version = 0;
};
struct LayerMsg {
    int id = 0;       // the same file can be shown twice for a moment
    std::string path; // UTF-8
    double alpha = 1;
    double time = 0; // seconds in the clip, at the moment of sending
    bool paused = false, loop = true;
    bool sound = false; // audible, so the picture has to stay in step
};
struct SceneMsg {
    std::vector<LayerMsg> layers; // bottom to top
    std::array<uint8_t, 3> fill{0, 0, 0};
    double at = 0; // ms on the page's clock, for the opacities
};
struct AlphaMsg {
    double at = 0; // ms on the page's clock
    std::vector<std::pair<int, double>> values; // layer, opacity
};
struct ClockMsg {
    int id = 0;
    double time = 0;
    bool paused = false, loop = true, sound = false;
    bool jump = false; // go to this time; otherwise it only tells where FreeShow is
};
struct TextMsg {
    int64_t seq = 0;
    uint64_t handle = 0; // valid in the sender's process
    int width = 0, height = 0;
};
// small copies of the video, for previews
struct PicturesMsg {
    int width = 0;  // 0 for none
    int every = 30; // ms, at least
};
// finished pictures for senders such as NDI
struct StreamMsg {
    std::string id;
    int width = 0, height = 0;
    double fps = 0;
    bool operator==(const StreamMsg&) const = default;
};
struct FramesMsg {
    std::vector<StreamMsg> streams; // at most 2
};
struct FrameDoneMsg {
    std::string id;
    int slot = 0;
};
struct Quit {};
using Message = std::variant<Hello, SceneMsg, AlphaMsg, ClockMsg, TextMsg, PicturesMsg, FramesMsg, FrameDoneMsg, Quit>;

std::optional<Message> parseMessage(std::string_view line, std::string& error);

std::string helloText(const std::string& gpu, uint64_t luid);
std::string shownText();
std::string playingText(int id);
std::string textDoneText(int64_t seq, const std::string& error);
std::string errorText(const std::string& what, const std::string& message);
