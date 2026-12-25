// reader_test <gpu> <folder with the test clips>: a drive that is slow, pauses or fails, first with invented files, then with videos
#include "../src/reader.h"
#include "stage.h"
#include <algorithm>
#include <random>

static double ms(std::chrono::steady_clock::time_point since) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count(); }
static uint8_t byteAt(int64_t i) { return (uint8_t)((i * 31 + (i >> 11)) ^ (i >> 19)); }

// what a drive does, shared with the test
struct Drive {
    std::atomic<int> reads{0}, pause{0}; // pause: ms before the next read answers, once
    std::atomic<bool> dead{false}, silent{false};
};
struct Fake : Source {
    Drive& d;
    int64_t length;
    std::unique_ptr<Source> file; // else invented bytes
    Fake(Drive& drive, int64_t n) : d(drive), length(n) {}
    Fake(Drive& drive, std::unique_ptr<Source> f) : d(drive), length(f->size()), file(std::move(f)) {}
    int64_t size() override { return length; }
    bool read(int64_t at, uint8_t* to, int n) override {
        d.reads++;
        if (const int wait = d.pause.exchange(0)) std::this_thread::sleep_for(std::chrono::milliseconds(wait));
        while (d.silent) // as a dead network; ends as Windows ends it
            if (SleepEx(1, FALSE); cancelled()) return false;
        if (d.dead) return false;
        if (file) return file->read(at, to, n);
        for (int i = 0; i < n; i++) to[i] = byteAt(at + i);
        return true;
    }
    static bool cancelled() { // CancelSynchronousIo reaches a read of a pipe that nobody writes to
        static HANDLE in = nullptr, out = nullptr;
        if (!in) CreatePipe(&in, &out, nullptr, 0);
        char c;
        DWORD n;
        return !ReadFile(in, &c, 1, &n, nullptr);
    }
};

static bool right(const std::vector<uint8_t>& data, int64_t at, int n) {
    for (int i = 0; i < n; i++)
        if (data[i] != byteAt(at + i)) return false;
    return true;
}

// reads a part and returns the longest wait in ms, or -1 when a byte is wrong
static double part(Reader& r, int64_t bytes, double mbPerSecond = 0) {
    std::vector<uint8_t> data(48 * 1024);
    double longest = 0;
    const auto begun = std::chrono::steady_clock::now();
    for (int64_t done = 0; done < bytes;) {
        const int64_t at = r.place();
        const auto t = std::chrono::steady_clock::now();
        const int n = r.read(data.data(), (int)std::min<int64_t>(data.size(), bytes - done));
        longest = std::max(longest, ms(t));
        if (n <= 0 || !right(data, at, n)) return -1;
        done += n;
        if (mbPerSecond) std::this_thread::sleep_until(begun + std::chrono::duration<double>(done / 1e6 / mbPerSecond));
    }
    return longest;
}

static void invented() {
    constexpr int64_t MB = 1000000;
    {
        Drive d;
        Reader r(std::make_unique<Fake>(d, 90 * MB + 123));
        std::mt19937 random(5);
        for (int i = 0; i < 300; i++) {
            const int64_t at = random() % (90 * MB);
            r.seek(at);
            CHECK(r.place() == at && part(r, std::min<int64_t>(random() % 400000 + 1, r.size() - at)) >= 0, "wrong bytes at %lld", at);
        }
        r.seek(90 * MB);
        std::vector<uint8_t> rest(1000);
        CHECK(r.read(rest.data(), 1000) == 123 && right(rest, 90 * MB, 123) && r.read(rest.data(), 1000) == 0, "the end");
    }
    { // a pause of a second is not noticed, also not where the file starts again
        Drive d;
        Reader r(std::make_unique<Fake>(d, 100 * MB));
        part(r, 1 * MB);
        std::this_thread::sleep_for(500ms);
        d.pause = 1000;
        double longest = part(r, 8 * MB, 6);
        CHECK(longest >= 0 && longest < 10, "waited %.0f ms in a pause of the drive", longest);
        r.seek(95 * MB);
        part(r, 100000);
        std::this_thread::sleep_for(300ms);
        d.pause = 1000;
        longest = part(r, 100 * MB - r.place(), 6);
        r.seek(0);
        longest = std::max(longest, part(r, 6 * MB, 6));
        CHECK(longest >= 0 && longest < 10, "waited %.0f ms at the start of the loop", longest);
        CHECK(r.ready() >= 30 * MB, "only %lld bytes ahead", r.ready());
    }
    { // a short file is read once and then plays on without its drive
        Drive d;
        Reader r(std::make_unique<Fake>(d, 40 * MB));
        for (int i = 0; i < 3; i++) {
            CHECK(part(r, 40 * MB) >= 0, "loop %d", i);
            r.seek(0);
            d.dead = true;
        }
        CHECK(d.reads == (40 * MB + Reader::BLOCK - 1) / Reader::BLOCK, "%d reads", d.reads.load());
    }
    { // a drive that comes back within the time, and one that does not
        Drive d;
        Reader r(std::make_unique<Fake>(d, 200 * MB));
        part(r, 1 * MB);
        d.dead = true;
        std::thread back([&] { std::this_thread::sleep_for(1500ms), d.dead = false; });
        CHECK(part(r, 80 * MB) >= 0, "a failure of 1.5 seconds");
        back.join();
        d.dead = true;
        const auto t = std::chrono::steady_clock::now();
        CHECK(part(r, 80 * MB) == -1 && ms(t) > 4500 && ms(t) < 7000, "gave up after %.0f ms", ms(t));
    }
    { // a dead network does not hold up the end
        Drive d;
        auto r = std::make_unique<Reader>(std::make_unique<Fake>(d, 200 * MB));
        part(*r, 1 * MB);
        d.silent = true;
        std::this_thread::sleep_for(100ms);
        std::thread reading([&] { part(*r, 100 * MB); });
        std::this_thread::sleep_for(300ms);
        CHECK(r->waiting(), "should wait");
        const auto t = std::chrono::steady_clock::now();
        r->cancel();
        reading.join();
        r.reset();
        CHECK(ms(t) < 500, "the end took %.0f ms", ms(t));
    }
}

static void videos(const std::string& gpu, const std::string& clips) {
    std::string error;
    auto d = Device::create(gpu, error);
    CHECK(d, "%s", error.c_str());
    if (!d) return;
    Drive drive;
    const OpenSource real = openSource;
    openSource = [&](const std::wstring& path, std::string& e) -> std::unique_ptr<Source> {
        auto file = real(path, e);
        return file ? std::make_unique<Fake>(drive, std::move(file)) : nullptr;
    };
    {
        Screen s(*d);
        const std::string A = clips + "/h264_1080p50_A.mp4", K = clips + "/h264_2160p50.mp4";
        One big = layer(1, K);
        big.video.time = 16.5; // 3.5 s before its end
        s.show(scene({big}), 0);
        s.run(1);
        const auto late = [&] { return s.layers.counters.late + s.layers.counters.skipped; };
        int64_t before = late();
        // the drive pauses for a second again and again: during the video, at its end and in a crossfade
        s.run(1, [&](auto&) { if (s.refresh % 50 == 25) drive.pause = 1000; });
        CHECK(late() == before, "%lld frames late in a pause", late() - before);
        s.run(2.5, [&](auto&) { if (s.refresh % 75 == 0) drive.pause = 1000; });
        CHECK(late() == before, "%lld frames late at the loop", late() - before);
        s.show(scene({big, layer(2, A, 0.5)}), s.seconds());
        s.run(1);
        before = late();
        s.run(2, [&](auto&) { if (s.refresh % 75 == 0) drive.pause = 1000; });
        CHECK(late() == before, "%lld frames late in a crossfade", late() - before);
        // it all goes away while the drive does not answer
        drive.silent = true;
        std::this_thread::sleep_for(50ms);
        s.clock(clockOf(1, 8, false, true), 0);
        const auto t = std::chrono::steady_clock::now();
        s.show(scene({}), s.seconds());
        s.layers.scene(scene({}), {}, s.seconds());
        s.run(0.2);
        CHECK(ms(t) < 400, "the screen waited %.0f ms", ms(t));
    }
    openSource = real;
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    if (std::string(argv[1]) == "nvidia" || argc > 3) invented();
    videos(argv[1], argv[2]);
    std::printf(failures ? "reader: %d failures\n" : "reader: all passed\n", failures);
    return failures ? 1 : 0;
}
