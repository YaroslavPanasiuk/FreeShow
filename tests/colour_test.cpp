// colour_test <gpu> <folder with the test clips> <folder with the labelled clips>: compares the engine's colours with those ffmpeg calculates
#include "../src/renderer.h"
#include "check.h"
#include "target.h"
#include <vector>

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    auto r = Renderer::create(*d, error);
    if (!r) return std::printf("%s\n", error.c_str()), 1;
    Target t(*d, 1920, 1080);

    r->draw(t.view.Get(), 1920, 1080, {}, nullptr, {10, 20, 30});
    CHECK(near3(t.at(*d, 960, 540), {10, 20, 30}, 0), "fill colour changed");

    const std::string clip = std::string(argv[2]) + "/h264_1080p50_A.mp4";
    std::vector<uint8_t> expected(1920 * 1080 * 3);
    FILE* p = _popen(("ffmpeg -v error -i \"" + clip + "\" -vf \"select=eq(n\\,100),scale=in_color_matrix=bt709:in_range=tv:out_range=pc:flags=accurate_rnd+full_chroma_int,format=rgb24\" -frames:v 1 -f rawvideo -").c_str(), "rb");
    size_t got = p ? fread(expected.data(), 1, expected.size(), p) : 0;
    if (p) _pclose(p);
    CHECK(got == expected.size(), "ffmpeg gave %zu bytes", got);

    auto dec = Decoder::open(*d, wide(clip), error);
    CHECK(dec, "%s", error.c_str());
    auto f = dec ? dec->waitFor(100, 5000) : nullptr;
    CHECK(f && f->index == 100, "frame 100 not decoded");
    if (f && got == expected.size()) {
        r->draw(t.view.Get(), 1920, 1080, {{f.get(), 1}}, nullptr, {0, 0, 0});
        const int points[][2] = {{40, 400}, {180, 400}, {380, 400}, {600, 400}, {940, 300}, {1280, 400}, {1480, 400}, {1680, 400}, {1860, 400}, {815, 670}, {1050, 670}, {1270, 670}, {815, 740}, {1050, 740}, {1700, 950}, {72, 48}, {250, 24}};
        for (auto& q : points) {
            const uint8_t* e = &expected[(q[1] * 1920 + q[0]) * 3];
            auto a = t.at(*d, q[0], q[1]);
            CHECK(near3(a, {e[0], e[1], e[2]}, 4), "at %d,%d: engine %d %d %d, ffmpeg %d %d %d", q[0], q[1], a[0], a[1], a[2], e[0], e[1], e[2]);
        }
        // a 16:9 video in a 4:3 screen: bars in the fill colour
        r->draw(t.view.Get(), 1440, 1080, {{f.get(), 1}}, nullptr, {10, 20, 30});
        CHECK(near3(t.at(*d, 720, 60), {10, 20, 30}, 0) && near3(t.at(*d, 720, 1020), {10, 20, 30}, 0), "no bars");
        CHECK(!near3(t.at(*d, 720, 300), {10, 20, 30}, 10), "no video between the bars");
        // the same without bars: the sides cut off, or squeezed
        r->draw(t.view.Get(), 1920, 1080, {{f.get(), 1}}, nullptr, {0, 0, 0});
        std::vector<std::array<int, 3>> whole;
        const int inside[][2] = {{380, 400}, {600, 400}, {940, 300}, {1280, 400}, {1480, 400}, {815, 670}, {1270, 670}};
        for (auto& q : inside) whole.push_back(t.at(*d, q[0], q[1]));
        for (Fit fit : {Fit::Cover, Fit::Fill}) {
            r->draw(t.view.Get(), 1440, 1080, {{f.get(), 1, fit}}, nullptr, {255, 0, 255});
            for (size_t i = 0; i < std::size(inside); i++) {
                const int x = fit == Fit::Cover ? inside[i][0] - 240 : inside[i][0] * 3 / 4;
                CHECK(near3(t.at(*d, x, inside[i][1]), whole[i], 6), "fit %d: another picture at %d,%d", (int)fit, x, inside[i][1]);
            }
            for (int x : {0, 1439})
                for (int y : {0, 1079}) CHECK(!near3(t.at(*d, x, y), {255, 0, 255}, 40), "fit %d: a gap at %d,%d", (int)fit, x, y);
        }
    }
    // two half-transparent videos over the fill colour, as a browser mixes them
    auto other = Decoder::open(*d, wide(std::string(argv[2]) + "/h264_1080p50_B.mp4"), error);
    auto o = other ? other->waitFor(40, 5000) : nullptr;
    CHECK(o, "%s", error.c_str());
    if (f && o) {
        const int points[][2] = {{180, 400}, {600, 400}, {940, 300}, {1280, 400}, {1700, 950}};
        std::vector<std::array<int, 3>> lower, upper;
        r->draw(t.view.Get(), 1920, 1080, {{f.get(), 1}}, nullptr, {0, 0, 0});
        for (auto& q : points) lower.push_back(t.at(*d, q[0], q[1]));
        r->draw(t.view.Get(), 1920, 1080, {{o.get(), 1}}, nullptr, {0, 0, 0});
        for (auto& q : points) upper.push_back(t.at(*d, q[0], q[1]));
        r->draw(t.view.Get(), 1920, 1080, {{f.get(), 0.3}, {o.get(), 0.6}}, nullptr, {200, 100, 50});
        for (size_t i = 0; i < std::size(points); i++) {
            std::array<int, 3> mixed;
            for (int k = 0; k < 3; k++) mixed[k] = (int)std::lround(((std::array<int, 3>{200, 100, 50})[k] * 0.7 + lower[i][k] * 0.3) * 0.4 + upper[i][k] * 0.6);
            auto a = t.at(*d, points[i][0], points[i][1]);
            CHECK(near3(a, mixed, 1), "mixed at %d,%d: %d %d %d instead of %d %d %d", points[i][0], points[i][1], a[0], a[1], a[2], mixed[0], mixed[1], mixed[2]);
        }
    }
    // The same green under different labels; the expected values are what Chromium shows for these files.
    // A matrix label counts only together with primaries and transfer, otherwise the height decides.
    const struct { const char* name; std::array<int, 3> rgb; } labelled[] = {{"ntsc_1080", {0, 191, 0}}, {"all709_480", {0, 161, 0}}, {"m709_480", {0, 191, 0}}, {"base720", {0, 161, 0}}};
    for (auto& l : labelled) {
        auto c = Decoder::open(*d, wide(std::string(argv[3]) + "/" + l.name + ".mp4"), error);
        auto g = c ? c->waitFor(5, 5000) : nullptr;
        CHECK(g, "%s: %s", l.name, error.c_str());
        if (!g) continue;
        r->draw(t.view.Get(), 1920, 1080, {{g.get(), 1}}, nullptr, {0, 0, 0});
        auto a = t.at(*d, 960, 540);
        CHECK(near3(a, l.rgb, 4), "%s: engine %d %d %d, Chromium %d %d %d", l.name, a[0], a[1], a[2], l.rgb[0], l.rgb[1], l.rgb[2]);
    }
    // 10 bits: eight fields side by side, again as Chromium shows them. Only for the small one without a label the colours it was made
    // from are expected: Chromium takes it for HD, unlike the same with 8 bits, and shows red as 192, 41, 36.
    const struct { const char* name; std::array<int, 3> rgb[8]; } deep[] = {
        {"ten_709", {{197, 28, 37}, {29, 178, 58}, {39, 58, 208}, {127, 128, 126}, {10, 11, 10}, {237, 238, 237}, {226, 197, 28}, {28, 197, 217}}},
        {"ten_full", {{198, 28, 37}, {29, 178, 59}, {39, 58, 209}, {127, 128, 127}, {10, 11, 10}, {238, 239, 237}, {227, 198, 28}, {28, 198, 217}}},
        {"ten_601", {{200, 30, 40}, {30, 180, 60}, {40, 60, 210}, {128, 128, 128}, {12, 12, 12}, {240, 240, 240}, {230, 200, 30}, {30, 200, 220}}},
        {"ten_vp9", {{197, 28, 37}, {29, 178, 58}, {39, 58, 208}, {127, 128, 126}, {10, 11, 10}, {237, 238, 237}, {226, 197, 28}, {28, 197, 217}}},
    };
    for (auto& v : deep) {
        auto c = Decoder::open(*d, wide(std::string(argv[3]) + "/" + v.name + ".mp4"), error);
        if (!c && std::string(v.name) == "ten_vp9" && error.find("not supported by the graphics card") != std::string::npos) {
            std::printf("  %s\n", error.c_str());
            continue;
        }
        auto g = c ? c->waitFor(5, 5000) : nullptr;
        CHECK(g, "%s: %s", v.name, c ? c->stats().error.c_str() : error.c_str());
        if (!g) continue;
        r->draw(t.view.Get(), 1920, 1080, {{g.get(), 1, Fit::Fill}}, nullptr, {0, 0, 0});
        for (int i = 0; i < 8; i++) {
            auto a = t.at(*d, 120 + i * 240, 540);
            CHECK(near3(a, v.rgb[i], 4), "%s, field %d: engine %d %d %d instead of %d %d %d", v.name, i, a[0], a[1], a[2], v.rgb[i][0], v.rgb[i][1], v.rgb[i][2]);
        }
    }
    std::printf(failures ? "colour: %d failures\n" : "colour: all passed\n", failures);
    return failures ? 1 : 0;
}
