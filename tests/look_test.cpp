// look_test <gpu> <folder with the test clips> <file from tests/reference>: FreeShow's settings for a video look as Chromium shows them
#include "../src/renderer.h"
#include "check.h"
#include "target.h"
#include <fstream>
#include <json.hpp>
#include <string>
#include <vector>

constexpr int BLOCK = 20;
constexpr std::array<uint8_t, 3> BEHIND{40, 80, 120};

static std::vector<uint8_t> means(Device& d, Target& t, int width, int height) {
    std::vector<uint8_t> out;
    ContextLock g(d);
    d.ctx->CopyResource(t.staging.Get(), t.texture.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    d.ctx->Map(t.staging.Get(), 0, D3D11_MAP_READ, 0, &m);
    for (int y = 0; y < height; y += BLOCK)
        for (int x = 0; x < width; x += BLOCK) {
            int sum[3] = {};
            for (int b = y; b < y + BLOCK; b++)
                for (int a = x; a < x + BLOCK; a++)
                    for (int k = 0; k < 3; k++) sum[k] += ((const uint8_t*)m.pData)[b * m.RowPitch + a * 4 + 2 - k];
            for (int s : sum) out.push_back((uint8_t)std::lround((double)s / (BLOCK * BLOCK)));
        }
    d.ctx->Unmap(t.staging.Get(), 0);
    return out;
}

static LayerMsg layerOf(const nlohmann::json& look) {
    nlohmann::json layer = look;
    layer["id"] = layer["video"] = 1;
    const nlohmann::json scene = {{"type", "scene"}, {"output", "a"}, {"fill", {0, 0, 0}}, {"layers", {layer}}, {"videos", {{{"id", 1}, {"path", "a"}}}}};
    std::string error;
    auto m = parseMessage(scene.dump(), error);
    CHECK(m, "%s: %s", scene.dump().c_str(), error.c_str());
    return m ? std::get<SceneMsg>(*m).layers.at(0) : LayerMsg{};
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    auto r = Renderer::create(*d, error);
    if (!r) return std::printf("%s\n", error.c_str()), 1;
    auto dec = Decoder::open(*d, wide(std::string(argv[2]) + "/h264_1080p50_A.mp4"), error);
    auto f = dec ? dec->waitFor(100, 5000) : nullptr;
    auto later = Decoder::open(*d, wide(std::string(argv[2]) + "/h264_1080p50_B.mp4"), error);
    auto o = later ? later->waitFor(40, 5000) : nullptr;
    if (!f || !o) return std::printf("%s\n", error.c_str()), 1;

    std::ifstream file(argv[3], std::ios::binary);
    int cases = 0;
    for (std::string line; std::getline(file, line); cases++) {
        const auto j = nlohmann::json::parse(line);
        const std::string name = j["name"];
        const int width = j["width"], height = j["height"], across = width / BLOCK;
        std::vector<uint8_t> expected(size_t(across) * (height / BLOCK) * 3);
        file.read((char*)expected.data(), expected.size());
        Target t(*d, width, height);
        const LayerMsg layer = layerOf(j["look"]);
        r->draw(t.view.Get(), width, height, {{f.get(), 1, layer.look}}, nullptr, BEHIND);
        const auto got = means(*d, t, width, height);
        int worst = 0, at = 0, many = 0;
        double sum = 0;
        for (size_t i = 0; i < got.size(); i++) {
            const int off = std::abs(got[i] - expected[i]);
            sum += off;
            many += off > 6;
            if (off > worst) worst = off, at = (int)i / 3;
        }
        std::printf("%-22s mean %.2f, %.1f %% over 6, most %d at %d,%d\n", name.c_str(), sum / got.size(), many * 100.0 / got.size(), worst, at % across * BLOCK, at / across * BLOCK);
        // at the sharp edges of the colour bars the plain picture is up to 6 off already, and strong filters make more of it
        CHECK(sum / got.size() < 1.5 && many <= (int)got.size() / 50 && worst <= 12, "%s: engine %d %d %d, Chromium %d %d %d", name.c_str(), got[at * 3], got[at * 3 + 1], got[at * 3 + 2], expected[at * 3], expected[at * 3 + 1], expected[at * 3 + 2]);
    }
    CHECK(cases == 22, "%d cases", cases);

    // A layer made of several pictures fades as one: the bars and the video over them, and a second video that fades in.
    Target t(*d, 1440, 1080);
    const auto show = [&](const std::vector<VideoLayer>& layers, std::array<uint8_t, 3> fill) {
        r->draw(t.view.Get(), 1440, 1080, layers, nullptr, fill);
        return means(*d, t, 1440, 1080);
    };
    Look bars;
    bars.fit = Fit::Blur;
    Look soft;
    soft.filters = {{Effect::Blur, 9}, {Effect::Saturate, 0.5}};
    for (const Look& look : {Look{}, bars, soft}) {
        const auto first = show({{f.get(), 1, look}}, BEHIND), second = show({{o.get(), 1, look}}, BEHIND), both = show({{f.get(), 1, look, o.get(), 0.25}}, BEHIND);
        const auto half = show({{f.get(), 0.5, look, o.get(), 0.25}}, BEHIND);
        int mixed = 0, faded = 0;
        for (size_t i = 0; i < both.size(); i++) {
            mixed = std::max(mixed, (int)std::abs(both[i] - (first[i] * 0.75 + second[i] * 0.25)));
            faded = std::max(faded, (int)std::abs(half[i] - (both[i] + BEHIND[i % 3]) / 2.0));
        }
        CHECK(mixed <= 2, "a quarter of the second video: %d off", mixed);
        CHECK(faded <= 2, "half faded: %d off", faded);
    }
    std::printf(failures ? "look: %d failures\n" : "look: all passed\n", failures);
    return failures ? 1 : 0;
}
