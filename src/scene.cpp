#include "scene.h"
#include <charconv>
#include <json.hpp>

using nlohmann::json;

static std::string write(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

std::optional<Message> parseMessage(std::string_view line, std::string& error) {
    const json j = json::parse(line, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return error = "not a JSON object", std::nullopt;
    try {
        const std::string type = j.at("type").get<std::string>();
        if (type == "hello") return Hello{j.at("v").get<int>()};
        if (type == "quit") return Quit{};
        if (type == "scene") {
            SceneMsg s;
            const json& video = j.at("video");
            if (!video.is_null()) {
                s.video = video.at("path").get<std::string>();
                s.startAt = video.value("startAt", 0.0);
            }
            const auto fill = j.at("fill").get<std::array<int, 3>>();
            for (int i = 0; i < 3; i++) {
                if (fill[i] < 0 || fill[i] > 255) return error = "fill is outside 0 to 255", std::nullopt;
                s.fill[i] = (uint8_t)fill[i];
            }
            return s;
        }
        if (type == "text") {
            TextMsg t;
            t.seq = j.at("seq").get<int64_t>();
            t.width = j.at("width").get<int>();
            t.height = j.at("height").get<int>();
            const std::string hex = j.at("handle").get<std::string>();
            const auto r = std::from_chars(hex.data(), hex.data() + hex.size(), t.handle, 16);
            if (r.ec != std::errc() || r.ptr != hex.data() + hex.size() || !t.handle) return error = "handle is not a hexadecimal number", std::nullopt;
            return t;
        }
        if (type == "pictures") {
            PicturesMsg p{j.at("width").get<int>(), j.value("every", 30)};
            if (p.width < 0 || p.every < 0) return error = "a negative number", std::nullopt;
            return p;
        }
        return error = "unknown message type: " + type, std::nullopt;
    } catch (const json::exception& e) {
        return error = e.what(), std::nullopt;
    }
}

std::string helloText(const std::string& gpu, uint64_t luid) {
    char hex[24];
    std::snprintf(hex, sizeof hex, "%llx", (unsigned long long)luid);
    return write({{"type", "hello"}, {"v", 1}, {"gpu", gpu}, {"luid", hex}});
}

std::string shownText() { return write({{"type", "shown"}}); }

std::string playingText(const std::string& path) { return write({{"type", "playing"}, {"path", path}}); }

std::string textDoneText(int64_t seq, const std::string& error) {
    json j = {{"type", "textDone"}, {"seq", seq}};
    if (!error.empty()) j["error"] = error;
    return write(j);
}

std::string errorText(const std::string& what, const std::string& message) { return write({{"type", "error"}, {"what", what}, {"message", message}}); }
