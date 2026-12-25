// decoder_test <gpu> <folder with the test clips>
#include "../src/decoder.h"
#include "barcode.h"
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

// a jump shows exactly the frame that belongs to the time
static void jumps(Device& d, const fs::path& clip) {
    std::string error;
    auto dec = Decoder::open(d, clip.wstring(), error);
    CHECK(dec && dec->waitFor(30, 3000), "%s", error.c_str());
    if (!dec) return;
    ComPtr<ID3D11Texture2D> staging;
    const auto lands = [&](int expected, const char* what) {
        auto f = dec->waitFor(0, 4000);
        const int code = f ? readBarcode(d, *f, staging) : -9;
        CHECK(f && f->index == 0 && code == expected && std::abs(f->time - expected / 50.0) < 0.001, "%s: frame %d at %.3f s instead of %d", what, code, f ? f->time : -1, expected);
        auto g = dec->waitFor(2, 1000);
        CHECK(g && readBarcode(d, *g, staging) == (expected + 2) % 1000, "%s: does not go on", what);
    };
    for (int frame : {0, 49, 365, 995}) {
        const auto t = std::chrono::steady_clock::now();
        dec->seek(frame / 50.0, false);
        CHECK(!dec->frameAt(0), "an old frame after the jump");
        lands(frame, "jump");
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        CHECK(ms < 1000, "a jump took %.0f ms", ms);
    }
    for (int i = 0; i < 20; i++) {
        dec->seek(i * 0.7, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    lands(665, "the last of 20 jumps");
    // the video goes on while the jump is under way
    const auto asked = std::chrono::steady_clock::now();
    dec->seek(5.98, true);
    auto f = dec->waitFor(0, 4000);
    const double passed = std::chrono::duration<double>(std::chrono::steady_clock::now() - asked).count();
    const double ahead = f ? 5.98 + passed - f->time : 9;
    CHECK(ahead > -0.03 && ahead < 0.1, "a jump while playing is %.3f s behind after %.3f s", ahead, passed);

    // without loop: the last frame, then nothing until the loop is wanted again
    dec->setLoop(false);
    dec->seek(19.9, false);
    f = dec->waitFor(4, 4000);
    CHECK(f && readBarcode(d, *f, staging) == 999, "the last frame");
    CHECK(!dec->waitFor(5, 200) && dec->stats().ended, "goes on after the end");
    dec->seek(60, false);
    f = dec->waitFor(0, 4000);
    CHECK(f && readBarcode(d, *f, staging) == 999, "a jump behind the end shows the last frame");
    dec->setLoop(true);
    f = dec->waitFor(1, 2000);
    CHECK(f && readBarcode(d, *f, staging) == 0 && f->time < 0.001, "the start again");
    dec->setLoop(false);
    dec->seek(1, false);
    lands(50, "after the end");

    // a second viewer that is a little behind still gets its own frame, but none from before a jump
    dec->setLoop(true);
    dec->seek(2, false);
    CHECK(dec->waitFor(10, 4000), "ten frames after the jump");
    for (int i : {9, 8, 10}) {
        f = dec->frameAt(i);
        CHECK(f && f->index == i && readBarcode(d, *f, staging) == 100 + i, "a viewer behind asked for %d and got %lld", i, f ? (long long)f->index : -1LL);
    }
    dec->seek(4, false);
    f = dec->waitFor(0, 4000);
    f = dec->frameAt(0);
    CHECK(f && readBarcode(d, *f, staging) == 200, "a frame from before the jump");

    Decoder::Start later;
    later.at = 12.4;
    dec = Decoder::open(d, clip.wstring(), error, later);
    if (dec) lands(620, "opened in the middle");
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

    jumps(*d, clips / "h264_1080p50_A.mp4");
    jumps(*d, clips / "hevc_2160p50.mp4");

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
    // FreeShow does these better or the card cannot do them; FreeShow remembers these words, so that it does not ask again
    const fs::path media = argc > 3 ? argv[3] : "";
    for (const char* name : {"hdr_pq", "hdr_hlg", "ten_h264"})
        if (argc > 3) refuses(*d, media / (std::string(name) + ".mp4"), "video format not supported");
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
