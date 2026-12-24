// decoder_test <gpu> <folder with the test clips>
#include "../src/decoder.h"
#include "check.h"
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

// The clips carry their frame number as a barcode: 40 blocks across, block 1 white, blocks 2 to 13 the bits.
static int readBarcode(Device& d, const VideoFrame& f, ComPtr<ID3D11Texture2D>& staging) {
    D3D11_TEXTURE2D_DESC desc;
    f.nv12->GetDesc(&desc);
    if (!staging) {
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(d.d3d->CreateTexture2D(&desc, nullptr, &staging)), "no staging texture");
        if (!staging) return -3;
    }
    const int block = f.width / 40;
    ContextLock g(d);
    D3D11_BOX box{0, (UINT)block & ~1u, 0, (UINT)block * 14, ((UINT)block & ~1u) + 2, 1};
    d.ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, f.nv12.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(d.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return -2;
    auto* row = (const uint8_t*)map.pData;
    int value = 0;
    if (row[block] < 180) value = -1;
    for (int k = 0; value >= 0 && k < 12; k++)
        if (row[block * (k + 2)] > 128) value |= 1 << k;
    d.ctx->Unmap(staging.Get(), 0);
    return value;
}

static void loop(Device& d, const fs::path& clip, int count) {
    std::string error;
    auto dec = Decoder::open(d, clip.wstring(), error);
    CHECK(dec, "%s: %s", clip.filename().string().c_str(), error.c_str());
    if (!dec) return;
    ComPtr<ID3D11Texture2D> staging;
    int wrong = 0;
    for (int i = 0; i < count && wrong < 5; i++) {
        auto f = dec->waitFor(i, 3000);
        if (!f || f->index != i) {
            CHECK(false, "frame %d: got %lld %s", i, f ? (long long)f->index : -1LL, dec->stats().error.c_str());
            wrong++;
            continue;
        }
        int code = readBarcode(d, *f, staging);
        if (code != i % 1000) wrong++;
        CHECK(code == i % 1000, "frame %d carries number %d", i, code);
    }
    CHECK(dec->info().frames == 1000, "clip length %lld", (long long)dec->info().frames);
    std::printf("  %s: %d frames read\n", clip.filename().string().c_str(), count);
}

static void refuses(Device& d, const fs::path& file, const char* expect) {
    std::string error;
    auto dec = Decoder::open(d, file.wstring(), error);
    CHECK(!dec, "opened a bad file");
    CHECK(error.find(expect) != std::string::npos, "error was: %s", error.c_str());
    std::printf("  refused: %s\n", error.c_str());
}

// clips that keep many frames for later: every one has to arrive, over the loop too
static void complete(Device& d, const fs::path& clip) {
    std::string error;
    auto dec = Decoder::open(d, clip.wstring(), error);
    CHECK(dec, "%s: %s", clip.filename().string().c_str(), error.c_str());
    for (int i = 0; dec && i < 230; i++) {
        auto f = dec->waitFor(i, 3000);
        CHECK(f && f->index == i, "%s, frame %d: %s", clip.filename().string().c_str(), i, dec->stats().error.c_str());
        if (!f) break;
    }
}

// MB of graphics memory while a clip plays
static double memory(Device& d, const fs::path& clip) {
    ComPtr<IDXGIAdapter3> adapter;
    d.adapter.As(&adapter);
    const auto now = [&] {
        DXGI_QUERY_VIDEO_MEMORY_INFO m{};
        adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &m);
        return m.CurrentUsage / 1048576.0;
    };
    const double before = now();
    std::string error;
    auto dec = Decoder::open(d, clip.wstring(), error);
    CHECK(dec && dec->waitFor(60, 5000), "%s", error.c_str());
    return now() - before;
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    const fs::path clips = argv[2];
    std::printf("on %s\n", d->name.c_str());

    loop(*d, clips / "h264_1080p50_A.mp4", 2500);
    loop(*d, clips / "hevc_2160p50.mp4", 1200);

    const fs::path temp = fs::temp_directory_path() / ("fsengine-test-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(temp);
    const fs::path cyrillic = temp / L"Тест відео 1.mp4";
    fs::copy_file(clips / "h264_1080p50_A.mp4", cyrillic);
    {
        auto dec = Decoder::open(*d, cyrillic.wstring(), error);
        CHECK(dec && dec->waitFor(10, 3000), "Cyrillic path: %s", error.c_str());
    }
    const fs::path text = temp / "text.mp4";
    std::ofstream(text) << "this is not a video\n";
    refuses(*d, temp / "missing.mp4", "cannot open");
    refuses(*d, text, "cannot open");
    refuses(*d, clips / "prores4444_1080p50_alpha.mov", "prores");
    fs::remove_all(temp);

    {
        auto dec = Decoder::open(*d, (clips / "h264_2160p50.mp4").wstring(), error);
        CHECK(dec, "%s", error.c_str());
        if (dec) {
            dec->waitFor(5, 3000);
            auto t = std::chrono::steady_clock::now();
            for (int i = 6; i <= 1005; i++) dec->waitFor(i, 3000);
            // copies are queued on the card, so wait until it has really done them
            D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
            ComPtr<ID3D11Query> done;
            d->d3d->CreateQuery(&q, &done);
            d->ctx->End(done.Get());
            while (d->ctx->GetData(done.Get(), nullptr, 0, 0) == S_FALSE) Sleep(0);
            double fps = 1000 / std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
            CHECK(fps > 100, "4K decoding reaches only %.0f fps", fps);
            std::printf("  4K H.264: %.0f fps\n", fps);
        }
    }
    if (argc > 3) {
        for (const char* name : {"refs16.mp4", "refs16_level30.mp4", "hevc_ref8.mp4"}) complete(*d, fs::path(argv[3]) / name);
        CHECK(framesKept(27, 52, 3840, 2160) == 5 && framesKept(27, 42, 1920, 1080) == 4 && framesKept(27, 31, 640, 360) == 16 && framesKept(27, 0, 640, 360) == 16, "H.264 limits");
        CHECK(framesKept(173, 153, 3840, 2160) == 6 && framesKept(173, 153, 1920, 1080) == 16 && framesKept(173, 123, 1920, 1080) == 6 && framesKept(173, 0, 1920, 1080) == 16, "HEVC limits");
    }
    if (std::string(argv[1]) == "nvidia") {
        for (const char* name : {"h264_2160p50.mp4", "hevc_2160p50.mp4"}) {
            const double mb = memory(*d, fs::path(argv[2]) / name);
            std::printf("  %s: %.0f MB read\n", name, mb);
            CHECK(mb > 50 && mb < 300, "%s takes %.0f MB", name, mb);
        }
    }
    std::printf(failures ? "decoder: %d failures\n" : "decoder: all passed\n", failures);
    return failures ? 1 : 0;
}
