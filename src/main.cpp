#include "link.h"
#include "layers.h"
#include "output.h"
#include "pictures.h"
#include "renderer.h"
#include "scene.h"
#include "sending.h"
#include "textlayer.h"
#include <cstdio>
#include <share.h>
#include <algorithm>
#include <array>
#include <map>

// fsengine --display \\.\DISPLAY1 | --at x,y [--file video] [--pipe name] [--gpu auto|nvidia|intel|amd] [--stats file.jsonl] [--max-seconds 600] [--alone-seconds 0]
// --pictures: make copies this wide even without a preview, for measuring
// --at: the screen that holds this pixel; --alone-seconds: end when nobody has been connected for so long; 0 for never
int wmain(int argc, wchar_t** argv) {
    std::map<std::string, std::string> options{{"display", "\\\\.\\DISPLAY1"}, {"gpu", "auto"}, {"max-seconds", "600"}};
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string name = utf8(argv[i]);
        if (name.rfind("--", 0) == 0) options[name.substr(2)] = utf8(argv[i + 1]);
    }
    const double maxSeconds = std::atof(options["max-seconds"].c_str());
    const double aloneSeconds = std::atof(options["alone-seconds"].c_str());
    std::string error;
    const auto stop = [&](int code) {
        std::fprintf(stderr, "fsengine: %s\n", error.c_str());
        return code;
    };

    if (options.count("at")) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // the position is in real pixels
        POINT point{};
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof monitor;
        if (sscanf_s(options["at"].c_str(), "%ld,%ld", &point.x, &point.y) != 2 || !GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONULL), &monitor)) return error = "no screen at " + options["at"], stop(4);
        options["display"] = utf8(monitor.szDevice);
    }
    auto device = Device::create(options["gpu"], error, wide(options["display"]));
    if (!device) return stop(2);
    auto renderer = Renderer::create(*device, error);
    if (!renderer) return stop(2);
    struct Copier {
        std::unique_ptr<Pictures> pictures;
        int layer = 0;
    };
    std::array<Copier, Layers::DECODING> copiers; // both videos of a crossfade go on in the preview
    for (auto& c : copiers)
        if (!(c.pictures = Pictures::create(*device, error))) return stop(2);
    std::unique_ptr<Link> link, pictureLink;
    std::unique_ptr<Sending> sending;
    if (options.count("pipe")) {
        link = Link::open(options["pipe"], helloText(device->name, ((uint64_t)(uint32_t)device->luid.HighPart << 32) | device->luid.LowPart), error);
        if (!link) return stop(3);
        pictureLink = Link::open(options["pipe"] + "-pictures", "", error);
        if (!pictureLink) return stop(3);
        auto frameLink = Link::open(options["pipe"] + "-frames", "", error);
        if (!frameLink) return stop(3);
        sending = std::make_unique<Sending>(*device, std::move(frameLink));
    }
    auto output = Output::open(*device, wide(options["display"]), !link, error);
    if (!output) return stop(4);

    FILE* log = nullptr;
    if (options.count("stats") && !(log = _wfsopen(wide(options["stats"]).c_str(), L"w", _SH_DENYWR))) return error = "cannot write the statistics file", stop(5);
    std::printf("fsengine: %s, %dx%d at %.3f Hz\n", device->name.c_str(), output->stats().width, output->stats().height, output->refreshHz());
    std::fflush(stdout);

    Layers layers(*device);
    TextLayer text(*device);
    std::array<uint8_t, 3> fill{0, 0, 0};
    std::vector<VideoLayer> videos;
    if (options.count("file")) {
        SceneMsg one;
        one.layers.push_back({1, options["file"]});
        layers.scene(one, 0);
    }
    const int always = std::atoi(options["pictures"].c_str());
    int asked = 0;
    double every = Pictures::EVERY;
    // The window opens when the picture is complete, because it covers one that is. Then the other side is told.
    bool complete = false, told = false;
    ULONGLONG lastText = 0, videoSince = 0;
    int64_t copies = 0, spared = -1;
    const auto tell = [&](const std::string& what, const std::string& message) {
        std::fprintf(stderr, "fsengine: %s: %s\n", what.c_str(), message.c_str());
        if (link) link->send(errorText(what, message));
    };

    const ULONGLONG begun = GetTickCount64();
    ULONGLONG logged = begun, connected = begun;
    output->run([&](int64_t refresh, double seconds, ID3D11RenderTargetView* target, int width, int height) {
        const ULONGLONG t = GetTickCount64();
        if (maxSeconds > 0 && t - begun > maxSeconds * 1000) return false;
        if (link && link->connected()) connected = t;
        if (link && aloneSeconds > 0 && t - connected > aloneSeconds * 1000) return false;
        Link::Line line;
        while (link && link->next(line)) {
            auto message = parseMessage(line.text, error);
            if (!message) {
                tell("message", error);
                continue;
            }
            if (std::holds_alternative<Quit>(*message)) return false;
            if (auto* hello = std::get_if<Hello>(&*message)) {
                if (hello->version != 1) tell("version", "this engine speaks version 1");
                told = false;
            }
            if (auto* scene = std::get_if<SceneMsg>(&*message)) {
                fill = scene->fill;
                layers.scene(*scene, seconds);
            }
            if (auto* alpha = std::get_if<AlphaMsg>(&*message)) layers.alpha(*alpha, seconds);
            if (auto* clock = std::get_if<ClockMsg>(&*message)) layers.clock(*clock, seconds);
            if (auto* wish = std::get_if<PicturesMsg>(&*message)) asked = wish->width, every = wish->every / 1000.0;
            if (auto* wish = std::get_if<FramesMsg>(&*message)) sending->want(*wish, output->refreshHz());
            if (auto* picture = std::get_if<TextMsg>(&*message)) {
                lastText = t;
                if (!text.take(line.sender, picture->handle, picture->seq, error)) {
                    std::fprintf(stderr, "fsengine: text: %s\n", error.c_str());
                    link->send(textDoneText(picture->seq, error));
                }
            }
        }
        if (link)
            for (int64_t seq : text.finished()) link->send(textDoneText(seq, ""));

        auto& frames = layers.frames(refresh, seconds, output->refreshHz());
        videos.clear();
        for (auto& l : frames) videos.push_back({l.frame.get(), l.alpha});
        const bool send = told && sending && sending->wanted();
        // the screen has gone, the receivers have not
        if (!target && send && refresh != spared) spared = refresh, target = sending->spare(width = output->stats().width, height = output->stats().height);
        if (target) {
            ContextLock g(*device);
            renderer->draw(target, width, height, videos, text.view(), fill);
            if (send) sending->take(target, refresh, seconds, layers.beat());
        }
        if (sending) sending->listen();
        const auto newest = std::find_if(frames.begin(), frames.end(), [&](auto& l) { return l.id == layers.newest(); });
        const VideoFrame* frame = newest == frames.end() ? nullptr : newest->frame.get();
        for (auto& c : copiers)
            if (std::none_of(frames.begin(), frames.end(), [&](auto& l) { return l.id == c.layer; })) c.layer = 0;
        for (auto l = frames.rbegin(); l != frames.rend(); ++l) {
            // receivers know a video by its path: of two with the same one the newer counts
            if (!l->frame || std::any_of(frames.begin(), frames.end(), [&](auto& o) { return o.id > l->id && o.frame && *o.path == *l->path; })) continue;
            auto c = std::find_if(copiers.begin(), copiers.end(), [&](auto& c) { return c.layer == l->id; });
            if (c == copiers.end()) c = std::find_if(copiers.begin(), copiers.end(), [](auto& c) { return !c.layer; });
            if (c == copiers.end()) continue;
            c->layer = l->id;
            c->pictures->want(always ? always : pictureLink && pictureLink->connected() ? asked : 0, always ? Pictures::EVERY : every);
            c->pictures->take(*l->frame, *l->path, seconds);
        }
        for (auto& c : copiers) {
            auto copy = c.pictures->ready();
            if (!c.layer) c.pictures->want(0);
            if (!copy || !c.layer) continue;
            copies++;
            if (pictureLink) pictureLink->sendBytes(pictureBytes(*copy));
        }
        if (link && !complete) {
            // a page without a video says nothing about one, so give it time
            if (!videoSince && (frame || (layers.empty() && lastText && t - begun > 2500))) videoSince = t;
            if (videoSince) complete = (lastText && t - lastText > 300) || t - videoSince > 3000;
            if (complete) output->reveal();
        }
        if (link && !told && output->visible() && link->connected()) {
            told = true;
            link->send(shownText());
        }
        if (int id; layers.takeError(error, id)) tell("video", error);
        if (sending && sending->takeError(error)) tell("frames", error);
        for (int id : layers.takeStarted())
            if (link) link->send(playingText(id));

        if (log && t - logged >= 1000) {
            logged = t;
            const OutputStats& o = output->stats();
            const DecoderStats d = layers.decoder();
            const auto [sent, leftOut] = sending ? sending->counts() : std::pair<int64_t, int64_t>{};
            std::fprintf(log, "{\"t\":%.3f,\"refreshes\":%lld,\"missed\":%lld,\"shown\":%lld,\"repeated\":%lld,\"skipped\":%lld,\"late\":%lld,\"decoded\":%lld,\"queued\":%d,\"gpuMs\":%.3f,\"hz\":%.3f,\"exactTiming\":%s,\"pictures\":%lld,\"behindSoundMs\":%.0f,\"decoders\":%d,\"sent\":%lld,\"leftOut\":%lld,\"longest\":{\"wait\":%.1f,\"lock\":%.1f,\"draw\":%.1f,\"present\":%.1f}}\n", (t - begun) / 1000.0, o.refreshes, o.missed, layers.counters.shown, layers.counters.repeated,
                         layers.counters.skipped, layers.counters.late, d.decoded, d.queued, o.gpuMs, o.refreshHz, o.exactTiming ? "true" : "false", copies, layers.counters.behindSound * 1000, layers.decoding(), sent, leftOut, o.waitMs, o.lockMs, o.drawMs, o.presentMs);
            output->resetLongest();
            std::fflush(log);
        }
        return true;
    });
    if (log) std::fclose(log);
    return 0;
}
