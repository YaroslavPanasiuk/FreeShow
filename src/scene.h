#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

// The messages of version 1: one JSON object per line. No graphics code.
struct Hello {
    int version = 0;
};
struct SceneMsg {
    std::optional<std::string> video; // path in UTF-8; empty for no video
    double startAt = 0;
    std::array<uint8_t, 3> fill{0, 0, 0};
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
struct Quit {};
using Message = std::variant<Hello, SceneMsg, TextMsg, PicturesMsg, Quit>;

std::optional<Message> parseMessage(std::string_view line, std::string& error);

std::string helloText(const std::string& gpu, uint64_t luid);
std::string shownText();
std::string playingText(const std::string& path);
std::string textDoneText(int64_t seq, const std::string& error);
std::string errorText(const std::string& what, const std::string& message);
