#pragma once
#include "look.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The messages of version 2: one JSON object per line. No graphics code.
struct Hello {
    int version = 0;
};
// a screen, or a picture without one for senders such as NDI
struct OutputMsg {
    std::string id;
    bool screen = true;
    int x = 0, y = 0; // a pixel on the screen
    int width = 0, height = 0; // without a screen
    double fps = 0;
    bool operator==(const OutputMsg&) const = default;
};
struct OutputsMsg {
    std::vector<OutputMsg> outputs; // all of them; what is missing ends
};
struct LayerMsg {
    int id = 0;    // the same video can be shown twice for a moment
    int video = 0;
    double alpha = 1;
    Look look;
};
// How a video runs. With a start, an end or a soft loop it goes from the end back to the start by a change to a second decoder.
struct Course {
    double speed = 1;
    double from = 0, to = 0; // seconds; to: 0 for the end of the file
    double soft = 0;         // seconds in which the end fades into the start
    bool operator==(const Course&) const = default;
};
// A video that runs. Outputs with the same number show the same one, decoded once.
struct VideoMsg {
    int id = 0;
    std::string path; // UTF-8
    double time = 0;  // seconds in the clip, at the moment of sending
    bool paused = false, loop = true;
    bool sound = false; // audible, so the picture has to stay in step
    Course course;
};
struct SceneMsg {
    std::string output;
    std::vector<LayerMsg> layers; // bottom to top
    std::vector<VideoMsg> videos; // of these layers; for one that runs already only the number counts
    std::array<uint8_t, 3> fill{0, 0, 0};
    double at = 0; // ms on the page's clock, for the opacities
};
struct AlphaMsg {
    std::string output;
    double at = 0; // ms on the page's clock
    std::vector<std::pair<int, double>> values; // layer, opacity
};
struct ClockMsg {
    int id = 0; // of the video
    double time = 0;
    bool paused = false, loop = true, sound = false;
    bool jump = false; // go to this time; otherwise it only tells where FreeShow is
    Course course;
};
struct TextMsg {
    std::string output;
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
    std::string output; // whose picture it sends
    bool operator==(const StreamMsg&) const = default;
};
struct FramesMsg {
    std::vector<StreamMsg> streams; // at most 8
};
struct FrameDoneMsg {
    std::string id;
    int slot = 0;
    std::string memory; // where the slot is
};
struct Ping {}; // wants to know whether everything still moves
struct Quit {};
using Message = std::variant<Ping, Hello, OutputsMsg, SceneMsg, AlphaMsg, ClockMsg, TextMsg, PicturesMsg, FramesMsg, FrameDoneMsg, Quit>;

std::optional<Message> parseMessage(std::string_view line, std::string& error);

std::string helloText(const std::string& gpu, uint64_t luid, unsigned long process);
std::string pongText(const std::vector<std::pair<std::string, int>>& idle); // for each output: ms since it last moved
std::string shownText(const std::string& output);
std::string playingText(const std::string& output, int layer);
std::string textDoneText(const std::string& output, int64_t seq, const std::string& error);
std::string errorText(const std::string& what, const std::string& message);
std::string videoErrorText(int video, const std::string& message);
std::string outputErrorText(const std::string& output, const std::string& message); // it has ended
