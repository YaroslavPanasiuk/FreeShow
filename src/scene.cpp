#include "scene.h"
#include <charconv>
#include <json.hpp>

using nlohmann::json;

static std::string write(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

static bool isOpacity(double a) { return a >= 0 && a <= 1; }

std::optional<Message> parseMessage(std::string_view line, std::string& error) {
    const json j = json::parse(line, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return error = "not a JSON object", std::nullopt;
    try {
        const std::string type = j.at("type").get<std::string>();
        if (type == "hello") return Hello{j.at("v").get<int>()};
        if (type == "quit") return Quit{};
        if (type == "scene") {
            SceneMsg s;
            s.at = j.value("at", 0.0);
            for (const json& l : j.at("layers")) {
                LayerMsg m;
                m.id = l.at("id").get<int>();
                m.path = l.at("path").get<std::string>();
                m.alpha = l.value("alpha", 1.0);
                m.time = l.value("time", 0.0);
                m.paused = l.value("paused", false);
                m.loop = l.value("loop", true);
                m.sound = l.value("sound", false);
                if (!isOpacity(m.alpha)) return error = "opacity is outside 0 to 1", std::nullopt;
                for (auto& other : s.layers)
                    if (other.id == m.id) return error = "two layers with one number", std::nullopt;
                s.layers.push_back(std::move(m));
            }
            const auto fill = j.at("fill").get<std::array<int, 3>>();
            for (int i = 0; i < 3; i++) {
                if (fill[i] < 0 || fill[i] > 255) return error = "fill is outside 0 to 255", std::nullopt;
                s.fill[i] = (uint8_t)fill[i];
            }
            return s;
        }
        if (type == "alpha") {
            AlphaMsg a;
            a.at = j.at("at").get<double>();
            for (const json& v : j.at("values")) {
                a.values.emplace_back(v.at(0).get<int>(), v.at(1).get<double>());
                if (!isOpacity(a.values.back().second)) return error = "opacity is outside 0 to 1", std::nullopt;
            }
            return a;
        }
        if (type == "clock") return ClockMsg{j.at("id").get<int>(), j.at("time").get<double>(), j.value("paused", false), j.value("loop", true), j.value("sound", false), j.value("jump", false)};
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
        if (type == "frames") {
            FramesMsg f;
            for (const json& v : j.at("streams")) {
                StreamMsg s{v.at("id").get<std::string>(), v.at("width").get<int>() & ~1, v.at("height").get<int>(), v.at("fps").get<double>()};
                if (s.width < 2 || s.height < 1 || s.width > 8192 || s.height > 8192) return error = "a size outside 2 to 8192", std::nullopt;
                if (!(s.fps > 0 && s.fps <= 240)) return error = "a rate outside 0 to 240", std::nullopt;
                for (auto& other : f.streams)
                    if (other.id == s.id) return error = "two streams with one name", std::nullopt;
                f.streams.push_back(std::move(s));
            }
            if (f.streams.size() > 8) return error = "more than eight streams", std::nullopt;
            return f;
        }
        if (type == "frameDone") return FrameDoneMsg{j.at("id").get<std::string>(), j.at("slot").get<int>()};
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

std::string playingText(int id) { return write({{"type", "playing"}, {"id", id}}); }

std::string textDoneText(int64_t seq, const std::string& error) {
    json j = {{"type", "textDone"}, {"seq", seq}};
    if (!error.empty()) j["error"] = error;
    return write(j);
}

std::string errorText(const std::string& what, const std::string& message) { return write({{"type", "error"}, {"what", what}, {"message", message}}); }
