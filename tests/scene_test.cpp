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
    if (auto s = as<SceneMsg>(R"({"type":"scene","at":1500.5,"fill":[1,2,255],"layers":[{"id":3,"path":"C:/Відео/a b.mp4","alpha":0.25,"time":2.5,"paused":true,"loop":false,"sound":true},{"id":4,"path":"b.mp4"}]})")) {
        CHECK(s->layers.size() == 2 && s->fill[0] == 1 && s->fill[2] == 255 && s->at == 1500.5, "scene");
        const LayerMsg &a = s->layers[0], &b = s->layers[1];
        CHECK(a.id == 3 && a.path == "C:/Відео/a b.mp4" && a.alpha == 0.25 && a.time == 2.5 && a.paused && !a.loop && a.sound, "first layer");
        CHECK(b.id == 4 && b.path == "b.mp4" && b.alpha == 1 && b.time == 0 && !b.paused && b.loop && !b.sound, "defaults");
    }
    if (auto s = as<SceneMsg>(R"({"type":"scene","layers":[],"fill":[0,0,0]})")) CHECK(s->layers.empty(), "no layers");
    if (auto a = as<AlphaMsg>(R"({"type":"alpha","at":20.5,"values":[[3,0.71],[4,1]]})")) CHECK(a->at == 20.5 && a->values.size() == 2 && a->values[0].first == 3 && a->values[0].second == 0.71 && a->values[1].second == 1, "alpha");
    if (auto c = as<ClockMsg>(R"({"type":"clock","id":3,"time":12.4,"paused":true,"loop":false,"sound":true,"jump":true})")) CHECK(c->id == 3 && c->time == 12.4 && c->paused && !c->loop && c->sound && c->jump, "clock");
    if (auto t = as<TextMsg>(R"({"type":"text","seq":7,"handle":"1a4c","width":1920,"height":1080})")) CHECK(t->seq == 7 && t->handle == 0x1a4c && t->width == 1920 && t->height == 1080, "text values");

    if (auto p = as<PicturesMsg>(R"({"type":"pictures","width":640})")) CHECK(p->width == 640 && p->every == 30, "values");
    if (auto p = as<PicturesMsg>(R"({"type":"pictures","width":640,"every":1000})")) CHECK(p->every == 1000, "every");

    if (auto f = as<FramesMsg>(R"({"type":"frames","streams":[{"id":"main","width":3840,"height":2160,"fps":50},{"id":"b","width":1281,"height":720,"fps":29.97}]})")) {
        CHECK(f->streams.size() == 2 && f->streams[0].id == "main" && f->streams[0].width == 3840 && f->streams[0].height == 2160 && f->streams[0].fps == 50, "values");
        CHECK(f->streams[1].width == 1280 && f->streams[1].fps == 29.97, "pixels go in pairs");
    }
    if (auto f = as<FramesMsg>(R"({"type":"frames","streams":[]})")) CHECK(f->streams.empty(), "none");
    if (auto f = as<FrameDoneMsg>(R"({"type":"frameDone","id":"main","slot":2})")) CHECK(f->id == "main" && f->slot == 2, "values");
    bad(R"({"type":"frames"})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":0,"height":1,"fps":50}]})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":20000,"height":100,"fps":50}]})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":100,"height":100,"fps":0}]})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":100,"height":100,"fps":50},{"id":"a","width":100,"height":100,"fps":50}]})");
    std::string nine;
    for (int i = 0; i < 9; i++) nine += (i ? "," : "") + std::string(R"({"id":"s)") + std::to_string(i) + R"(","width":100,"height":100,"fps":50})";
    bad((R"({"type":"frames","streams":[)" + nine + "]}").c_str());
    bad(R"({"type":"frameDone","id":"main"})");

    bad("");
    bad(R"({"type":"pictures"})");
    bad(R"({"type":"pictures","width":-1})");
    bad("{");
    bad("[1]");
    bad(R"({"v":1})");
    bad(R"({"type":"dance"})");
    bad(R"({"type":"hello"})");
    bad(R"({"type":"scene","fill":[0,0,0]})");
    bad(R"({"type":"scene","layers":[],"fill":[0,0,300]})");
    bad(R"({"type":"scene","layers":["a.mp4"],"fill":[0,0,0]})");
    bad(R"({"type":"scene","layers":[{"id":1}],"fill":[0,0,0]})");
    bad(R"({"type":"scene","layers":[{"id":1,"path":"a","alpha":1.5}],"fill":[0,0,0]})");
    bad(R"({"type":"scene","layers":[{"id":1,"path":"a"},{"id":1,"path":"b"}],"fill":[0,0,0]})");
    bad(R"({"type":"alpha","at":1,"values":[[3]]})");
    bad(R"({"type":"alpha","at":1,"values":[[3,-0.1]]})");
    bad(R"({"type":"clock","id":3})");
    bad(R"({"type":"text","seq":7,"handle":"xyz","width":1,"height":1})");
    bad(R"({"type":"text","seq":"7","handle":"1a","width":1,"height":1})");

    CHECK(textDoneText(7, "") == R"({"seq":7,"type":"textDone"})", "%s", textDoneText(7, "").c_str());
    CHECK(playingText(4) == R"({"id":4,"type":"playing"})", "%s", playingText(4).c_str());
    CHECK(errorText("video", "bad \xff").find("bad") != std::string::npos, "broken text must not throw");
    std::printf(failures ? "scene: %d failures\n" : "scene: all passed\n", failures);
    return failures ? 1 : 0;
}
