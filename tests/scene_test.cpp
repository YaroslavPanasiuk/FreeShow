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
    if (auto h = as<Hello>(R"({"type":"hello","v":2})")) CHECK(h->version == 2, "version");
    as<Quit>(R"({"type":"quit"})");
    as<Ping>(R"({"type":"ping"})");
    CHECK(pongText({{"main", 5}, {"two", 3000}}) == R"({"idle":{"main":5,"two":3000},"type":"pong"})", "%s", pongText({{"main", 5}, {"two", 3000}}).c_str());
    if (auto o = as<OutputsMsg>(R"({"type":"outputs","outputs":[{"id":"main","at":[-3200,1080]},{"id":"stream","size":[1921,1080],"fps":50}]})")) {
        CHECK(o->outputs.size() == 2 && o->outputs[0] == (OutputMsg{"main", true, -3200, 1080}), "a screen");
        CHECK(o->outputs[1] == (OutputMsg{"stream", false, 0, 0, 1920, 1080, 50}), "no screen");
    }
    if (auto o = as<OutputsMsg>(R"({"type":"outputs","outputs":[]})")) CHECK(o->outputs.empty(), "none");
    if (auto s = as<SceneMsg>(R"({"type":"scene","output":"main","at":1500.5,"fill":[1,2,255],"layers":[{"id":3,"video":7,"alpha":0.25,"fit":"cover"},{"id":4,"video":8},{"id":5,"video":7,"fit":"fill"}],"videos":[{"id":7,"path":"C:/Відео/a b.mp4","time":2.5,"paused":true,"loop":false,"sound":true},{"id":8,"path":"b.mp4"}]})")) {
        CHECK(s->output == "main" && s->layers.size() == 3 && s->videos.size() == 2 && s->fill[0] == 1 && s->fill[2] == 255 && s->at == 1500.5, "scene");
        const LayerMsg &a = s->layers[0], &b = s->layers[1];
        CHECK(a.id == 3 && a.video == 7 && a.alpha == 0.25 && a.look.fit == Fit::Cover, "first layer");
        CHECK(b.id == 4 && b.video == 8 && b.alpha == 1 && b.look == Look{} && s->layers[2].look.fit == Fit::Fill, "defaults of a layer");
        const VideoMsg &v = s->videos[0], &w = s->videos[1];
        CHECK(v.id == 7 && v.path == "C:/Відео/a b.mp4" && v.time == 2.5 && v.paused && !v.loop && v.sound, "first video");
        CHECK(w.id == 8 && w.path == "b.mp4" && w.time == 0 && !w.paused && w.loop && !w.sound, "defaults of a video");
    }
    if (auto s = as<SceneMsg>(R"({"type":"scene","output":"a","fill":[0,0,0],"layers":[{"id":1,"video":1,"fit":"blur","behind":[8,0.4],"flip":[false,true],"at":1,"filter":[["hue-rotate",-90],["blur",12]]}],"videos":[{"id":1,"path":"a","speed":1.5,"from":2,"to":10,"soft":0.5}]})")) {
        const Look& l = s->layers[0].look;
        CHECK(l.fit == Fit::Blur && l.behindBlur == 8 && l.behindOpacity == 0.4 && !l.flipX && l.flipY && l.at == 1, "look");
        CHECK(l.filters == (std::vector<Filter>{{Effect::HueRotate, -90}, {Effect::Blur, 12}}), "filters");
        CHECK(s->videos[0].course == (Course{1.5, 2, 10, 0.5}), "course");
    }
    if (auto s = as<SceneMsg>(R"({"type":"scene","output":"a","layers":[],"videos":[],"fill":[0,0,0]})")) CHECK(s->layers.empty(), "no layers");
    if (auto a = as<AlphaMsg>(R"({"type":"alpha","output":"a","at":20.5,"values":[[3,0.71],[4,1]]})")) CHECK(a->output == "a" && a->at == 20.5 && a->values.size() == 2 && a->values[0].first == 3 && a->values[0].second == 0.71 && a->values[1].second == 1, "alpha");
    if (auto c = as<ClockMsg>(R"({"type":"clock","id":3,"time":12.4,"paused":true,"loop":false,"sound":true,"jump":true})")) CHECK(c->id == 3 && c->time == 12.4 && c->paused && !c->loop && c->sound && c->jump, "clock");
    if (auto c = as<ClockMsg>(R"({"type":"clock","id":3,"time":1,"speed":0.5,"from":1,"to":3,"soft":1})")) CHECK(c->course == (Course{0.5, 1, 3, 1}), "course");
    if (auto t = as<TextMsg>(R"({"type":"text","output":"a","seq":7,"handle":"1a4c","width":1920,"height":1080})")) CHECK(t->output == "a" && t->seq == 7 && t->handle == 0x1a4c && t->width == 1920 && t->height == 1080, "text values");

    if (auto p = as<PicturesMsg>(R"({"type":"pictures","width":640})")) CHECK(p->width == 640 && p->every == 30, "values");
    if (auto p = as<PicturesMsg>(R"({"type":"pictures","width":640,"every":1000})")) CHECK(p->every == 1000, "every");

    if (auto f = as<FramesMsg>(R"({"type":"frames","streams":[{"id":"main","width":3840,"height":2160,"output":"o","fps":50},{"id":"b","width":1281,"height":720,"output":"o","fps":29.97}]})")) {
        CHECK(f->streams.size() == 2 && f->streams[0].id == "main" && f->streams[0].width == 3840 && f->streams[0].height == 2160 && f->streams[0].fps == 50 && f->streams[0].output == "o", "values");
        CHECK(f->streams[1].width == 1280 && f->streams[1].fps == 29.97, "pixels go in pairs");
    }
    if (auto f = as<FramesMsg>(R"({"type":"frames","streams":[]})")) CHECK(f->streams.empty(), "none");
    if (auto f = as<FrameDoneMsg>(R"({"type":"frameDone","id":"main","slot":2,"memory":"m1"})")) CHECK(f->id == "main" && f->slot == 2 && f->memory == "m1", "values");
    bad(R"({"type":"frames"})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":0,"height":1,"output":"o","fps":50}]})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":20000,"height":100,"output":"o","fps":50}]})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":100,"height":100,"output":"o","fps":0}]})");
    bad(R"({"type":"frames","streams":[{"id":"a","width":100,"height":100,"output":"o","fps":50},{"id":"a","width":100,"height":100,"output":"o","fps":50}]})");
    std::string nine;
    for (int i = 0; i < 9; i++) nine += (i ? "," : "") + std::string(R"({"id":"s)") + std::to_string(i) + R"(","width":100,"height":100,"output":"o","fps":50})";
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
    const auto badScene = [](const std::string& layers, const std::string& videos, const char* fill = "[0,0,0]", const char* start = R"({"type":"scene","output":"a",)") {
        bad((start + (R"("layers":)" + layers) + R"(,"videos":)" + videos + R"(,"fill":)" + fill + "}").c_str());
    };
    const std::string video = R"([{"id":1,"path":"a"}])";
    badScene("[]", "[]", "[0,0,300]");
    badScene("[]", "[]", "[0,0,0]", R"({"type":"scene",)");
    badScene(R"(["a.mp4"])", video);
    badScene(R"([{"id":1}])", video);
    badScene(R"([{"id":1,"video":2}])", video);
    badScene(R"([{"id":1,"video":1,"alpha":1.5}])", video);
    badScene(R"([{"id":1,"video":1,"fit":"round"}])", video);
    badScene(R"([{"id":1,"video":1},{"id":1,"video":1}])", video);
    badScene(R"([{"id":1,"video":1}])", R"([{"id":1,"path":"a"},{"id":1,"path":"b"}])");
    badScene(R"([{"id":1,"video":1,"filter":[["sparkle",1]]}])", video);
    badScene(R"([{"id":1,"video":1,"filter":[["blur",-1]]}])", video);
    badScene(R"([{"id":1,"video":1,"at":2}])", video);
    badScene(R"([{"id":1,"video":1,"behind":[6,2]}])", video);
    for (const char* wrong : {R"("speed":0)", R"("speed":17)", R"("from":-1)", R"("to":-1)", R"("soft":-1)"}) {
        badScene("[]", std::string(R"([{"id":1,"path":"a",)") + wrong + "}]");
        bad((std::string(R"({"type":"clock","id":3,"time":1,)") + wrong + "}").c_str());
    }
    std::string many;
    for (int i = 0; i < 13; i++) many += std::string(i ? "," : "") + R"(["invert",1])";
    badScene(R"([{"id":1,"video":1,"filter":[)" + many + "]}]", video);
    bad(R"({"type":"outputs"})");
    bad(R"({"type":"outputs","outputs":[{"id":"a"}]})");
    bad(R"({"type":"outputs","outputs":[{"id":"a","at":[1]}]})");
    bad(R"({"type":"outputs","outputs":[{"id":"a","at":[1,1]},{"id":"a","at":[2,2]}]})");
    bad(R"({"type":"outputs","outputs":[{"id":"a","size":[0,1080],"fps":50}]})");
    bad(R"({"type":"outputs","outputs":[{"id":"a","size":[1920,1080],"fps":0}]})");
    for (const char* kind : {R"("at":[0,0])", R"("size":[640,360],"fps":50)"}) {
        std::string five;
        for (int i = 0; i < 5; i++) five += (i ? "," : "") + std::string(R"({"id":"s)") + std::to_string(i) + "\"," + kind + "}";
        bad((R"({"type":"outputs","outputs":[)" + five + "]}").c_str());
    }
    bad(R"({"type":"alpha","output":"a","at":1,"values":[[3]]})");
    bad(R"({"type":"alpha","output":"a","at":1,"values":[[3,-0.1]]})");
    bad(R"({"type":"alpha","at":1,"values":[]})");
    bad(R"({"type":"clock","id":3})");
    bad(R"({"type":"text","output":"a","seq":7,"handle":"xyz","width":1,"height":1})");
    bad(R"({"type":"text","output":"a","seq":"7","handle":"1a","width":1,"height":1})");

    CHECK(textDoneText("a", 7, "") == R"({"output":"a","seq":7,"type":"textDone"})", "%s", textDoneText("a", 7, "").c_str());
    CHECK(playingText("a", 4) == R"({"id":4,"output":"a","type":"playing"})", "%s", playingText("a", 4).c_str());
    CHECK(videoErrorText(4, "x") == R"({"message":"x","type":"error","video":4,"what":"video"})", "%s", videoErrorText(4, "x").c_str());
    CHECK(outputErrorText("a", "x") == R"({"message":"x","output":"a","type":"error","what":"output"})", "%s", outputErrorText("a", "x").c_str());
    CHECK(errorText("video", "bad \xff").find("bad") != std::string::npos, "broken text must not throw");
    std::printf(failures ? "scene: %d failures\n" : "scene: all passed\n", failures);
    return failures ? 1 : 0;
}
