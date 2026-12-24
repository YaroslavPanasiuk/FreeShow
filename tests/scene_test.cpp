#include "../src/scene.h"
#include "check.h"

template <class T> static std::optional<T> as(const char* line) {
    std::string error;
    auto m = parseMessage(line, error);
    if (!m || !std::holds_alternative<T>(*m)) {
        CHECK(false, "%s: %s", line, error.c_str());
        return std::nullopt;
    }
    return std::get<T>(*m);
}

static void bad(const char* line) {
    std::string error;
    CHECK(!parseMessage(line, error) && !error.empty(), "accepted: %s", line);
}

int main() {
    if (auto h = as<Hello>(R"({"type":"hello","v":1})")) CHECK(h->version == 1, "version");
    as<Quit>(R"({"type":"quit"})");
    if (auto s = as<SceneMsg>(R"({"type":"scene","video":{"path":"C:/Відео/a b.mp4","startAt":2.5},"fill":[1,2,255]})")) {
        CHECK(s->video && *s->video == "C:/Відео/a b.mp4", "path");
        CHECK(s->startAt == 2.5 && s->fill[0] == 1 && s->fill[2] == 255, "values");
    }
    if (auto s = as<SceneMsg>(R"({"type":"scene","video":null,"fill":[0,0,0]})")) CHECK(!s->video, "video should be empty");
    if (auto t = as<TextMsg>(R"({"type":"text","seq":7,"handle":"1a4c","width":1920,"height":1080})")) CHECK(t->seq == 7 && t->handle == 0x1a4c && t->width == 1920 && t->height == 1080, "text values");

    if (auto p = as<PicturesMsg>(R"({"type":"pictures","width":640})")) CHECK(p->width == 640 && p->every == 30, "values");
    if (auto p = as<PicturesMsg>(R"({"type":"pictures","width":640,"every":1000})")) CHECK(p->every == 1000, "every");

    bad("");
    bad(R"({"type":"pictures"})");
    bad(R"({"type":"pictures","width":-1})");
    bad("{");
    bad("[1]");
    bad(R"({"v":1})");
    bad(R"({"type":"dance"})");
    bad(R"({"type":"hello"})");
    bad(R"({"type":"scene","fill":[0,0,0]})");
    bad(R"({"type":"scene","video":null,"fill":[0,0,300]})");
    bad(R"({"type":"scene","video":"a.mp4","fill":[0,0,0]})");
    bad(R"({"type":"text","seq":7,"handle":"xyz","width":1,"height":1})");
    bad(R"({"type":"text","seq":"7","handle":"1a","width":1,"height":1})");

    CHECK(textDoneText(7, "") == R"({"seq":7,"type":"textDone"})", "%s", textDoneText(7, "").c_str());
    CHECK(playingText("C:/Відео/a.mp4") == R"({"path":"C:/Відео/a.mp4","type":"playing"})", "%s", playingText("C:/Відео/a.mp4").c_str());
    CHECK(errorText("video", "bad \xff").find("bad") != std::string::npos, "broken text must not throw");
    std::printf(failures ? "scene: %d failures\n" : "scene: all passed\n", failures);
    return failures ? 1 : 0;
}
