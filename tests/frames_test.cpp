// frames_test <gpu>: the finished picture for NDI
#include "../src/frames.h"
#include "check.h"
#include "target.h"
#include <chrono>
#include <json.hpp>
#include <mutex>
#include <set>

using namespace std::chrono_literals;
using nlohmann::json;
using Rgb = std::array<int, 3>;
static const Rgb BARS[] = {{255, 255, 255}, {128, 128, 128}, {16, 16, 16}, {0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {200, 120, 60}};

struct Heard {
    std::mutex m;
    std::vector<json> all;
    size_t read = 0;
    std::optional<json> next(int ms = 1000) {
        for (const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);; std::this_thread::sleep_for(1ms)) {
            {
                std::lock_guard g(m);
                if (read < all.size()) return all[read++];
            }
            if (std::chrono::steady_clock::now() > end) return std::nullopt;
        }
    }
};

// what another process sees
struct Shared {
    HANDLE h = nullptr;
    const uint8_t* p = nullptr;
    explicit Shared(const std::string& name) {
        h = OpenFileMappingW(FILE_MAP_READ, FALSE, wide(name).c_str());
        if (h) p = (const uint8_t*)MapViewOfFile(h, FILE_MAP_READ, 0, 0, 0);
    }
    ~Shared() { close(); }
    void close() {
        if (p) UnmapViewOfFile(p);
        if (h) CloseHandle(h);
        p = nullptr;
        h = nullptr;
    }
};

static Rgb rgbAt(const uint8_t* uyvy, int width, int x, int y) {
    const uint8_t* c = uyvy + (size_t)y * width * 2 + x / 2 * 4;
    const double Y = (c[x % 2 ? 3 : 1] - 16) / 219.0, cb = (c[0] - 128) / 224.0, cr = (c[2] - 128) / 224.0;
    const auto to8 = [](double v) { return (int)std::lround(std::clamp(v * 255, 0.0, 255.0)); };
    return {to8(Y + 1.5748 * cr), to8(Y - 0.187324 * cb - 0.468124 * cr), to8(Y + 1.8556 * cb)};
}

static ComPtr<ID3D11Texture2D> picture(Device& d, int w, int h, const std::function<Rgb(int, int)>& colour) {
    std::vector<uint8_t> data((size_t)w * h * 4, 255);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const Rgb c = colour(x, y);
            for (int k = 0; k < 3; k++) data[((size_t)y * w + x) * 4 + k] = (uint8_t)c[2 - k];
        }
    D3D11_TEXTURE2D_DESC desc{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
    D3D11_SUBRESOURCE_DATA init{data.data(), (UINT)w * 4, 0};
    ComPtr<ID3D11Texture2D> t;
    d.d3d->CreateTexture2D(&desc, &init, &t);
    return t;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;

    for (const bool scaled : {false, true}) {
        const int w = scaled ? 3840 : 1920, h = scaled ? 2160 : 1080;
        Heard heard;
        auto f = Frames::create(*d, {"main", 1920, 1080, 50}, [&](const std::string& s) { std::lock_guard g(heard.m); heard.all.push_back(json::parse(s)); }, error);
        CHECK(f, "%s", error.c_str());
        if (!f) return 1;
        const json a = json::parse(f->announcement(50));
        CHECK(a["type"] == "frames" && a["id"] == "main" && a["slots"] == Frames::SLOTS && a["slotBytes"] == 1920 * 1080 * 2 && a["width"] == 1920 && a["height"] == 1080, "%s", a.dump().c_str());
        Shared s(a["memory"]);
        CHECK(s.p, "no shared memory");
        if (!s.p) return 1;

        auto bars = picture(*d, w, h, [&](int x, int) { return BARS[x * 8 / w]; });
        CHECK(f->take(bars.Get()), "not taken");
        auto m = heard.next();
        CHECK(m && (*m)["type"] == "frame" && (*m)["id"] == "main", "no picture");
        if (!m) return 1;
        const uint8_t* p = s.p + (size_t)1920 * 1080 * 2 * (int)(*m)["slot"];
        for (int i = 0; i < 8; i++)
            for (int y : {0, 540, 1079}) {
                const Rgb got = rgbAt(p, 1920, i * 240 + 120, y);
                CHECK(near3(got, BARS[i], 2), "%s bar %d row %d: %d %d %d", scaled ? "scaled" : "same size", i, y, got[0], got[1], got[2]);
            }
        // both sides of an edge keep their colour
        CHECK(near3(rgbAt(p, 1920, 238, 5), BARS[0], 3) && near3(rgbAt(p, 1920, 242, 5), BARS[1], 3), "the edge has moved");
        f->done((*m)["slot"]);

        // a different grey for each picture: none is overwritten before it is given back
        std::vector<ComPtr<ID3D11Texture2D>> grey;
        for (int i = 0; i < 8; i++) grey.push_back(picture(*d, w, h, [&](int, int) { return Rgb{i * 30, i * 30, i * 30}; }));
        std::vector<std::pair<int, int>> have; // slot, grey
        for (int i = 0; i < Frames::SLOTS; i++) {
            CHECK(f->take(grey[i].Get()), "picture %d not taken", i);
            if (auto g = heard.next()) have.push_back({(*g)["slot"], i});
        }
        std::set<int> different;
        for (auto& x : have) different.insert(x.first);
        CHECK((int)different.size() == Frames::SLOTS, "%zu places", different.size());
        CHECK(!f->take(grey[6].Get()) && f->leftOut == 1, "taken without a free place");
        CHECK(!heard.next(60), "a picture without a place");
        for (auto [slot, i] : have) {
            const Rgb got = rgbAt(s.p + (size_t)1920 * 1080 * 2 * slot, 1920, 900, 500);
            CHECK(near3(got, {i * 30, i * 30, i * 30}, 2), "picture %d was overwritten: %d", i, got[0]);
        }
        f->done(have[1].first);
        f->done(have[1].first); // twice does no harm
        f->done(99);
        CHECK(f->take(grey[7].Get()), "the free place is not used");
        m = heard.next();
        CHECK(m && (*m)["slot"] == have[1].first, "another place than the free one");
        CHECK(!f->take(grey[7].Get()), "one place given back twice");
        f->allDone(); // the reader has gone
        for (int i = 0; i < 50; i++) {
            const auto t0 = std::chrono::steady_clock::now();
            f->take(grey[i % 8].Get());
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            CHECK(ms < 15, "waited %.1f ms", ms);
            if (auto g = heard.next()) f->done((*g)["slot"]);
        }
        s.close();
        f.reset();
        Shared after(a["memory"]);
        CHECK(!after.h, "the memory is still there");
    }
    std::printf(failures ? "frames: %d failures\n" : "frames: all passed\n", failures);
    return failures ? 1 : 0;
}
