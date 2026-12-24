// pictures_test <gpu> <folder with the test clips>: the small copies for previews
#include "../src/pictures.h"
#include "../src/renderer.h"
#include "check.h"
#include "target.h"
#include <chrono>
#include <cstring>
#include <thread>

using namespace std::chrono_literals;

static std::optional<Picture> arrives(Pictures& p) {
    for (const auto end = std::chrono::steady_clock::now() + 100ms; std::chrono::steady_clock::now() < end; std::this_thread::yield())
        if (auto got = p.ready()) return got;
    return std::nullopt;
}

static std::array<int, 3> rgbAt(const Picture& p, int x, int y) {
    const double Y = p.nv12[y * p.width + x];
    const uint8_t* c = &p.nv12[p.width * p.height + y / 2 * p.width + x / 2 * 2];
    const double cb = c[0] - 128, cr = c[1] - 128;
    const auto to8 = [](double v) { return (int)std::lround(std::clamp(v, 0.0, 255.0)); };
    return {to8(Y + 1.402 * cr), to8(Y - 0.344136 * cb - 0.714136 * cr), to8(Y + 1.772 * cb)};
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    auto r = Renderer::create(*d, error);
    auto p = Pictures::create(*d, error);
    if (!r || !p) return std::printf("%s\n", error.c_str()), 1;
    const std::string folder = argv[2];

    auto dec = Decoder::open(*d, wide(folder + "/h264_1080p50_A.mp4"), error);
    auto f = dec ? dec->waitFor(100, 5000) : nullptr;
    CHECK(f, "%s", error.c_str());
    if (!f) return 1;
    p->take(*f, "a", 1);
    CHECK(!arrives(*p), "a picture nobody asked for");

    p->want(640);
    p->take(*f, "C:/Відео/a.mp4", 2);
    auto pic = arrives(*p);
    CHECK(pic, "no picture");
    if (pic) {
        CHECK(pic->width == 640 && pic->height == 360 && pic->nv12.size() == 345600, "%dx%d, %zu bytes", pic->width, pic->height, pic->nv12.size());
        CHECK(pic->path == "C:/Відео/a.mp4", "path");
        Target t(*d, 1920, 1080);
        r->draw(t.view.Get(), 1920, 1080, {{f.get(), 1}}, nullptr, {0, 0, 0});
        const int points[][2] = {{40, 400}, {180, 400}, {380, 400}, {600, 400}, {940, 300}, {1280, 400}, {1480, 400}, {1680, 400}, {1860, 400}, {1700, 950}};
        for (auto& q : points) {
            // the same square in both: single pixels carry noise that the small picture averages out
            const int x = q[0] / 6 * 2, y = q[1] / 6 * 2;
            std::array<int, 3> little{}, large = t.mean(*d, x * 3, y * 3, 6);
            for (int i = 0; i < 4; i++)
                for (int k = 0; k < 3; k++) little[k] += rgbAt(*pic, x + i % 2, y + i / 2)[k];
            for (int& v : little) v = (v + 2) / 4;
            CHECK(near3(little, large, 3), "at %d,%d: small %d %d %d, large %d %d %d", q[0], q[1], little[0], little[1], little[2], large[0], large[1], large[2]);
        }
        const std::string bytes = pictureBytes(*pic);
        uint32_t head[5] = {};
        if (bytes.size() >= sizeof head) std::memcpy(head, bytes.data(), sizeof head);
        CHECK(head[0] == 0x43505346 && head[1] == 640 && head[2] == 360 && head[3] == pic->path.size() && head[4] == 345600, "head %x %u %u %u %u", head[0], head[1], head[2], head[3], head[4]);
        CHECK(bytes.size() == sizeof head + head[3] + head[4] && bytes.substr(sizeof head, head[3]) == pic->path, "length %zu", bytes.size());
    }

    // 50 frames a second, but not 50 pictures
    int count = 0;
    for (int i = 0; i < 50; i++) {
        auto g = dec->waitFor(101 + i, 1000);
        if (g) p->take(*g, "a", 3 + i * 0.02);
        if (arrives(*p)) count++;
        if (i % 2) CHECK(!p->ready(), "two pictures for one frame");
    }
    CHECK(count == 25, "%d pictures in a second", count);

    // the same frame again is no news, a new size is
    f = dec->waitFor(160, 1000);
    p->take(*f, "a", 5);
    CHECK(arrives(*p), "no picture");
    p->take(*f, "a", 6);
    CHECK(!arrives(*p), "the same frame twice");
    p->want(320);
    p->take(*f, "a", 7);
    pic = arrives(*p);
    CHECK(pic && pic->width == 320 && pic->height == 180, "the new size");
    // a jump in a paused video: the same number, another frame
    VideoFrame jumped = *f;
    jumped.time += 1;
    p->take(jumped, "a", 7.5);
    CHECK(arrives(*p), "no picture after a jump");
    // nobody fetches them: they are dropped and nothing waits
    for (int i = 0; i < 20; i++) {
        auto g = dec->waitFor(161 + i, 1000);
        const auto t0 = std::chrono::steady_clock::now();
        if (g) p->take(*g, "b", 8 + i * 0.1);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(ms < 15, "waited %.1f ms", ms);
    }
    // rarely, for a last picture in case the engine ends
    p->want(640, 1.0);
    count = 0;
    for (int i = 0; i < 50; i++) {
        auto g = dec->waitFor(181 + i, 1000);
        if (g) p->take(*g, "b", 30 + i * 0.02);
        if (i % 10 == 0 && arrives(*p)) count++;
    }
    CHECK(count == 1, "%d pictures in a second", count);
    p->want(0);
    CHECK(!arrives(*p), "pictures after the end");

    // never wider than the video, or than the limit
    p->want(5000);
    p->take(*f, "a", 40);
    pic = arrives(*p);
    CHECK(pic && pic->width == Pictures::WIDEST && pic->height == 720, "width %d", pic ? pic->width : 0);
    if (argc > 3) {
        auto little = Decoder::open(*d, wide(std::string(argv[3]) + "/m709_480.mp4"), error);
        auto g = little ? little->waitFor(3, 5000) : nullptr;
        CHECK(g, "%s", error.c_str());
        if (g) p->take(*g, "s", 41);
        pic = arrives(*p);
        CHECK(g && pic && pic->width == (g->width & ~1), "a small video: %d of %d", pic ? pic->width : 0, g ? g->width : 0);
        // a video with the other colour rule
        if (pic) CHECK(near3(rgbAt(*pic, pic->width / 2, pic->height / 2), {0, 191, 0}, 4), "green: %d %d %d", rgbAt(*pic, pic->width / 2, pic->height / 2)[0], rgbAt(*pic, pic->width / 2, pic->height / 2)[1], rgbAt(*pic, pic->width / 2, pic->height / 2)[2]);
    }
    auto big = Decoder::open(*d, wide(folder + "/h264_2160p50.mp4"), error);
    auto h = big ? big->waitFor(5, 5000) : nullptr;
    CHECK(h, "%s", error.c_str());
    p->want(640);
    if (h) p->take(*h, "4K", 42);
    pic = arrives(*p);
    CHECK(pic && pic->width == 640 && pic->height == 360, "4K");
    std::printf(failures ? "pictures: %d failures\n" : "pictures: all passed\n", failures);
    return failures ? 1 : 0;
}
