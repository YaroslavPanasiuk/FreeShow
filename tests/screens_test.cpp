// screens_test <gpu> <folder with the test clips> <fsengine.exe>: several outputs in the real program, without a window.
// Their pictures are read as FreeShow's sender does it.
#include "program.h"

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string gpu = argv[1], clips = argv[2], A = clips + "/h264_1080p50_A.mp4", B = clips + "/h264_1080p50_B.mp4";
    {
        Engine e;
        if (!e.start(argv[3], gpu)) return std::printf("the engine did not start\n"), 1;
        e.main.say({{"type", "hello"}, {"v", 2}});
        e.frames.say({{"type", "hello"}, {"v", 2}});
        CHECK(e.wait({{"type", "hello"}, {"v", 2}}, 3), "no greeting");
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("b")}}});
        e.main.say({{"type", "frames"}, {"streams", {stream("a", "a"), stream("b", "b"), stream("a-small", "a", 1280, 720)}}});
        e.main.say(scene("a", {{1, A}}));
        e.main.say(scene("b", {{1, A}}));
        e.text("a"), e.text("b");
        CHECK(e.wait({{"type", "playing"}, {"output", "a"}, {"id", 1}}, 5) && e.wait({{"type", "playing"}, {"output", "b"}, {"id", 1}}, 5), "both should play");
        CHECK(e.wait({{"type", "shown"}, {"output", "a"}}, 5) && e.wait({{"type", "shown"}, {"output", "b"}}, 5), "both should be shown");
        std::this_thread::sleep_for(500ms);
        auto got = e.watch(3);
        for (const char* id : {"a", "b", "a-small"}) CHECK(got[id].size() >= 147 && got[id].size() <= 153 && uneven(got[id]) == 0, "%s: %zu pictures in 3 s, %d uneven steps", id, got[id].size(), uneven(got[id]));
        const auto apart = [&] {
            int most = 0;
            for (auto& x : got["a"])
                for (auto& y : got["b"])
                    if (std::abs(x.at - y.at) < 0.004) most = std::max(most, std::min((x.number - y.number + 1000) % 1000, (y.number - x.number + 1000) % 1000));
            return most;
        };
        CHECK(apart() <= 1, "%d frames apart", apart());

        // a scene, its colour and its text answer belong to one output; the other goes on
        e.main.say(scene("b", {}, {255, 255, 255}));
        e.main.say({{"type", "text"}, {"output", "b"}, {"seq", 5}, {"handle", "1"}, {"width", 10}, {"height", 10}});
        got = e.watch(1);
        CHECK(uneven(got["a"]) == 0 && got["a"].size() > 45, "a was disturbed: %d uneven of %zu", uneven(got["a"]), got["a"].size());
        CHECK(!got["b"].empty() && got["b"].back().corner > 230 && got["a"].back().corner < 60, "the colour went to the wrong output");
        CHECK(e.wait({{"type", "textDone"}, {"output", "b"}, {"seq", 5}}, 1), "no answer about the text of b");

        // outputs come and go ten times while a plays
        e.forget();
        std::thread changes([&] {
            for (int i = 0; i < 10; i++) {
                e.main.say({{"type", "outputs"}, {"outputs", i % 2 ? json::array({hidden("a"), hidden("b")}) : json::array({hidden("a")})}});
                if (i % 2) e.main.say(scene("b", {{1, A}})), e.text("b");
                std::this_thread::sleep_for(200ms);
            }
        });
        got = e.watch(2.2);
        changes.join();
        CHECK(uneven(got["a"]) == 0 && got["a"].size() > 100, "a while b came and went: %d uneven of %zu", uneven(got["a"]), got["a"].size());
        CHECK(e.wait({{"type", "shown"}, {"output", "b"}}, 3), "b is not shown again");
        got = e.watch(0.5);
        CHECK(got["b"].size() > 20 && got["b"].back().number >= 0 && apart() <= 1, "b after ten changes: %zu pictures, %d apart", got["b"].size(), apart());

        // a stream moves to another output: no picture of the old one afterwards
        e.main.say(scene("b", {}, {255, 255, 255}));
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("a", "b")})}});
        std::this_thread::sleep_for(500ms);
        got = e.watch(0.5);
        int wrong = 0;
        for (auto& x : got["a"]) wrong += x.corner < 230;
        CHECK(got["a"].size() > 20 && wrong == 0, "moved stream: %zu pictures, %d of the old output", got["a"].size(), wrong);
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("a", "a")})}});

        // a video that cannot be played names its number, the others go on; so does a missing screen
        std::this_thread::sleep_for(500ms);
        e.main.say(scene("b", {{7, clips + "/prores4444_1080p50_alpha.mov"}}));
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("b"), {{"id", "gone"}, {"at", {99999, 99999}}}}}});
        got = e.watch(1);
        CHECK(e.wait({{"type", "error"}, {"what", "video"}, {"video", 7}}, 1), "no word about the video");
        CHECK(e.wait({{"type", "error"}, {"what", "output"}, {"output", "gone"}}, 1), "no word about the missing screen");
        CHECK(uneven(got["a"]) == 0 && got["a"].size() > 45, "a was disturbed by the others' errors: %d uneven", uneven(got["a"]));

        // another rate
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("c", 1280, 720, 25)}}});
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("c", "c", 1280, 720)})}});
        e.main.say(scene("c", {{1, A}}));
        e.text("c");
        CHECK(e.wait({{"type", "shown"}, {"output", "c"}}, 3), "c is not shown");
        std::this_thread::sleep_for(100ms);
        got = e.watch(1);
        CHECK(got["c"].size() >= 24 && got["c"].size() <= 26, "25 a second: %zu", got["c"].size());

        // with nobody receiving FreeShow asks for one picture a second, and no more are drawn; a receiver gets all of them at once
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("c", "c", 1280, 720, 1)})}});
        std::this_thread::sleep_for(1500ms);
        const int64_t before = e.drawn("c");
        got = e.watch(3);
        const int64_t idle = e.drawn("c") - before;
        CHECK(before > 0 && idle >= 2 && idle <= 5 && got["c"].size() >= 2 && got["c"].size() <= 4, "idle: %d drawn, %zu sent in 3 s", (int)idle, got["c"].size());
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("c", "c", 1280, 720)})}});
        std::this_thread::sleep_for(100ms);
        got = e.watch(1);
        CHECK(got["c"].size() >= 24 && got["c"].size() <= 26, "a receiver came: %zu", got["c"].size());

        // it covers a window that shows the video already, so it waits until it is told what to show and that has faded in
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("late")}}});
        e.text("late");
        CHECK(!e.wait({{"type", "shown"}, {"output", "late"}}, 3.5), "shown without a word about videos");
        json faint = scene("late", {{1, A}});
        faint["layers"][0]["alpha"] = 0.0;
        e.main.say(faint);
        CHECK(e.wait({{"type", "playing"}, {"output", "late"}, {"id", 1}}, 3), "it should play before it is shown");
        CHECK(!e.wait({{"type", "shown"}, {"output", "late"}}, 1), "shown before the video has faded in");
        e.main.say({{"type", "alpha"}, {"output", "late"}, {"at", 10.0}, {"values", {{1, 1.0}}}});
        CHECK(e.wait({{"type", "shown"}, {"output", "late"}}, 1), "not shown with the complete picture");
        // without a video, too
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("plain")}}});
        e.main.say(scene("plain", {}));
        e.text("plain");
        CHECK(e.wait({{"type", "shown"}, {"output", "plain"}}, 2), "not shown without a video");
        std::lock_guard g(e.m);
        int errors = 0;
        for (auto& j : e.heard) errors += j["type"] == "error";
        CHECK(errors == 2, "%d errors instead of 2", errors);
    }
    std::printf(failures ? "screens: %d failures\n" : "screens: all passed\n", failures);
    return failures ? 1 : 0;
}
