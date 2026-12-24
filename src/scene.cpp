#include "scene.h"
#include <algorithm>
#include <charconv>
#include <json.hpp>

using nlohmann::json;

static std::string write(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

static bool isOpacity(double a) { return a >= 0 && a <= 1; }
static bool isSize(int w, int h) { return w >= 2 && h >= 1 && w <= 8192 && h <= 8192; }
static bool isRate(double fps) { return fps > 0 && fps <= 240; }

std::optional<Message> parseMessage(std::string_view line, std::string& error) {
    const json j = json::parse(line, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return error = "not a JSON object", std::nullopt;
    try {
        const std::string type = j.at("type").get<std::string>();
        if (type == "hello") return Hello{j.at("v").get<int>()};
        if (type == "quit") return Quit{};
        if (type == "outputs") {
            OutputsMsg all;
            int screens = 0;
            for (const json& v : j.at("outputs")) {
                OutputMsg o;
                o.id = v.at("id").get<std::string>();
                o.screen = v.contains("at");
                if (o.screen) {
                    const auto at = v.at("at").get<std::array<int, 2>>();
                    o.x = at[0], o.y = at[1];
                    screens++;
                } else {
                    const auto size = v.at("size").get<std::array<int, 2>>();
                    o.width = size[0] & ~1, o.height = size[1];
                    o.fps = v.at("fps").get<double>();
                    if (!isSize(o.width, o.height) || !isRate(o.fps)) return error = "a size or rate that is not possible", std::nullopt;
                }
                if (std::any_of(all.outputs.begin(), all.outputs.end(), [&](auto& other) { return other.id == o.id; })) return error = "two outputs with one name", std::nullopt;
                all.outputs.push_back(std::move(o));
            }
            if (screens > 4 || all.outputs.size() - screens > 4) return error = "more than four outputs of one kind", std::nullopt;
            return all;
        }
        if (type == "scene") {
            SceneMsg s;
            s.output = j.at("output").get<std::string>();
            s.at = j.value("at", 0.0);
            for (const json& v : j.at("videos")) {
                VideoMsg m;
                m.id = v.at("id").get<int>();
                m.path = v.at("path").get<std::string>();
                m.time = v.value("time", 0.0);
                m.paused = v.value("paused", false);
                m.loop = v.value("loop", true);
                m.sound = v.value("sound", false);
                if (std::any_of(s.videos.begin(), s.videos.end(), [&](auto& other) { return other.id == m.id; })) return error = "two videos with one number", std::nullopt;
                s.videos.push_back(std::move(m));
            }
            for (const json& l : j.at("layers")) {
                LayerMsg m;
                m.id = l.at("id").get<int>();
                m.video = l.at("video").get<int>();
                m.alpha = l.value("alpha", 1.0);
                const std::string fit = l.value("fit", "contain");
                if (fit == "cover") m.fit = Fit::Cover;
                else if (fit == "fill") m.fit = Fit::Fill;
                else if (fit != "contain") return error = "unknown fit: " + fit, std::nullopt;
                if (!isOpacity(m.alpha)) return error = "opacity is outside 0 to 1", std::nullopt;
                if (std::any_of(s.layers.begin(), s.layers.end(), [&](auto& other) { return other.id == m.id; })) return error = "two layers with one number", std::nullopt;
                if (std::none_of(s.videos.begin(), s.videos.end(), [&](auto& v) { return v.id == m.video; })) return error = "a layer without its video", std::nullopt;
                s.layers.push_back(m);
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
            a.output = j.at("output").get<std::string>();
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
            t.output = j.at("output").get<std::string>();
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
                StreamMsg s{v.at("id").get<std::string>(), v.at("width").get<int>() & ~1, v.at("height").get<int>(), v.at("fps").get<double>(), v.at("output").get<std::string>()};
                if (!isSize(s.width, s.height)) return error = "a size outside 2 to 8192", std::nullopt;
                if (!isRate(s.fps)) return error = "a rate outside 0 to 240", std::nullopt;
                for (auto& other : f.streams)
                    if (other.id == s.id) return error = "two streams with one name", std::nullopt;
                f.streams.push_back(std::move(s));
            }
            if (f.streams.size() > 8) return error = "more than eight streams", std::nullopt;
            return f;
        }
        if (type == "frameDone") return FrameDoneMsg{j.at("id").get<std::string>(), j.at("slot").get<int>(), j.at("memory").get<std::string>()};
        return error = "unknown message type: " + type, std::nullopt;
    } catch (const json::exception& e) {
        return error = e.what(), std::nullopt;
    }
}

std::string helloText(const std::string& gpu, uint64_t luid) {
    char hex[24];
    std::snprintf(hex, sizeof hex, "%llx", (unsigned long long)luid);
    return write({{"type", "hello"}, {"v", 2}, {"gpu", gpu}, {"luid", hex}});
}

std::string shownText(const std::string& output) { return write({{"type", "shown"}, {"output", output}}); }

std::string playingText(const std::string& output, int layer) { return write({{"type", "playing"}, {"output", output}, {"id", layer}}); }

std::string textDoneText(const std::string& output, int64_t seq, const std::string& error) {
    json j = {{"type", "textDone"}, {"output", output}, {"seq", seq}};
    if (!error.empty()) j["error"] = error;
    return write(j);
}

std::string errorText(const std::string& what, const std::string& message) { return write({{"type", "error"}, {"what", what}, {"message", message}}); }

std::string videoErrorText(int video, const std::string& message) { return write({{"type", "error"}, {"what", "video"}, {"video", video}, {"message", message}}); }

std::string outputErrorText(const std::string& output, const std::string& message) { return write({{"type", "error"}, {"what", "output"}, {"output", output}, {"message", message}}); }
