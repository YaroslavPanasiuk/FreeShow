#include "screens.h"
#include <cstdio>
#include <share.h>
#include <timeapi.h>

// fsengine [--pipe name] [--gpu auto|nvidia|intel|amd] [--stats file.jsonl] [--max-seconds 600] [--alone-seconds 0]
// On its own, without a pipe: --display \\.\DISPLAY1[,\\.\DISPLAY2] | --at x,y [--file video]
// With a pipe the outputs come from there; --at then only tells which screen counts for --gpu auto.
// --pictures: make copies this wide even without a preview, for measuring
// --alone-seconds: end when nobody has been connected for so long; 0 for never
// --lose-after: act after so many seconds as if the graphics driver was reset, for tests
// Ends with 0, or 2: no graphics device, 3: no pipe, 4: no screen, 5: no statistics, 6: the graphics device was lost, 7: it could not end properly
int wmain(int argc, wchar_t** argv) {
    std::map<std::string, std::string> options{{"gpu", "auto"}, {"max-seconds", "600"}};
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string name = utf8(argv[i]);
        if (name.rfind("--", 0) == 0) options[name.substr(2)] = utf8(argv[i + 1]);
    }
    const double maxSeconds = std::atof(options["max-seconds"].c_str());
    const double aloneSeconds = std::atof(options["alone-seconds"].c_str());
    const double loseAfter = std::atof(options["lose-after"].c_str());
    std::string error;
    const auto stop = [&](int code) {
        std::fprintf(stderr, "fsengine: %s\n", error.c_str());
        return code;
    };

    if (options.count("at")) {
        int x, y;
        if (sscanf_s(options["at"].c_str(), "%d,%d", &x, &y) != 2 || displayAt(x, y).empty()) return error = "no screen at " + options["at"], stop(4);
        options["display"] = utf8(displayAt(x, y));
    } else if (!options.count("display")) options["display"] = "\\\\.\\DISPLAY1";
    std::vector<std::wstring> displays;
    for (std::string rest = options["display"]; !rest.empty();) {
        const size_t comma = rest.find(',');
        displays.push_back(wide(rest.substr(0, comma)));
        rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
    }

    // at once and without closing anything, which could hang with a driver in trouble; FreeShow starts the program again
    HANDLE lost;
    RegisterWaitForSingleObject(&lost, deviceLost(), [](void*, BOOLEAN) {
        std::fprintf(stderr, "fsengine: the graphics device was lost\n");
        std::fflush(stderr);
        TerminateProcess(GetCurrentProcess(), 6);
    }, nullptr, INFINITE, WT_EXECUTEONLYONCE);
    auto device = Device::create(options["gpu"], error, displays[0]);
    if (!device) return stop(2);
    auto renderer = Renderer::create(*device, error);
    if (!renderer) return stop(2);
    const HANDLE news = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::unique_ptr<Link> link, pictureLink, frameLink;
    if (options.count("pipe")) {
        link = Link::open(options["pipe"], helloText(device->name, ((uint64_t)(uint32_t)device->luid.HighPart << 32) | device->luid.LowPart, GetCurrentProcessId()), error);
        if (link) pictureLink = Link::open(options["pipe"] + "-pictures", "", error);
        if (pictureLink) frameLink = Link::open(options["pipe"] + "-frames", "", error);
        if (!frameLink) return stop(3);
        link->notify(news);
        frameLink->notify(news);
    }
    FILE* log = nullptr;
    if (options.count("stats") && !(log = _wfsopen(wide(options["stats"]).c_str(), L"w", _SH_DENYWR))) return error = "cannot write the statistics file", stop(5);

    timeBeginPeriod(1);
    int code = 0;
    {
        Shared shared(*device, *renderer, link.get(), pictureLink.get(), frameLink.get(), std::atoi(options["pictures"].c_str()));
        Screens screens(shared);
        if (!link) {
            SceneMsg one;
            if (options.count("file")) one.layers = {{1, 1}}, one.videos = {{1, options["file"]}};
            const auto players = shared.videos.players(one);
            for (size_t i = 0; i < displays.size(); i++) {
                auto s = std::make_unique<Screen>(shared, OutputMsg{std::to_string(i + 1)}, displays[i], true);
                s->post(Screen::Scene{one, players});
                screens.add(std::move(s));
            }
        }

        const ULONGLONG begun = GetTickCount64();
        ULONGLONG logged = begun, connected = begun;
        bool asked = false;
        std::vector<ScreenStats> all;
        for (bool go = true; go;) {
            WaitForSingleObject(news, 10);
            const ULONGLONG t = GetTickCount64();
            if (maxSeconds > 0 && t - begun > maxSeconds * 1000) break;
            if (loseAfter > 0 && t - begun > loseAfter * 1000) SetEvent(deviceLost());
            if (link && link->connected()) connected = t;
            if (link && aloneSeconds > 0 && t - connected > aloneSeconds * 1000) break;
            if (!link && !screens.running()) {
                code = t - begun < 2000 ? 4 : 0; // closed, or could not open
                break;
            }
            Link::Line line;
            while (go && link && link->next(line)) {
                auto message = parseMessage(line.text, error);
                if (!message) shared.tell("message", error);
                else if (std::holds_alternative<Quit>(*message)) {
                    go = false;
                    // a driver or a drive that does not answer must not keep the program
                    std::thread([] { Sleep(8000), TerminateProcess(GetCurrentProcess(), 7); }).detach();
                } else if (std::holds_alternative<Ping>(*message)) link->send(pongText(screens.idle()));
                else {
                    if (auto* hello = std::get_if<Hello>(&*message); hello && hello->version != 2) shared.tell("version", "this engine speaks version 2");
                    screens.take(*message, line.sender);
                }
            }
            while (go && frameLink && frameLink->next(line)) {
                auto message = parseMessage(line.text, error);
                if (!message) shared.tell("frames", error);
                else if (std::holds_alternative<Hello>(*message)) screens.newReader();
                else if (std::holds_alternative<FrameDoneMsg>(*message)) screens.take(*message, line.sender);
            }
            if (!log) continue;
            if (!asked && t - logged >= 1000) {
                logged = t;
                asked = true;
                screens.askReports();
            }
            if (!asked || (!screens.reports(all) && t - logged < 200)) continue;
            asked = false;
            if (all.empty()) continue;
            // the first output's numbers stand for themselves, too: the scripts for one screen read them
            const auto numbers = [&](const ScreenStats& s) {
                char text[900];
                const auto& [id, o, v, d, copies, sent, leftOut] = s;
                std::snprintf(text, sizeof text, "\"refreshes\":%lld,\"missed\":%lld,\"shown\":%lld,\"repeated\":%lld,\"skipped\":%lld,\"late\":%lld,\"decoded\":%lld,\"queued\":%d,\"aheadMB\":%.1f,\"gpuMs\":%.3f,\"hz\":%.3f,\"exactTiming\":%s,\"pictures\":%lld,\"behindSoundMs\":%.0f,\"sent\":%lld,\"leftOut\":%lld,\"longest\":{\"wait\":%.1f,\"prepare\":%.1f,\"lock\":%.1f,\"draw\":%.1f,\"present\":%.1f}",
                              o.refreshes, o.missed, v.shown, v.repeated, v.skipped, v.late, d.decoded, d.queued, d.ahead / 1e6, o.gpuMs, o.refreshHz, o.exactTiming ? "true" : "false", copies, v.behindSound * 1000, sent, leftOut, o.waitMs, o.prepareMs, o.lockMs, o.drawMs, o.presentMs);
                return std::string(text);
            };
            std::string outputs;
            for (auto& s : all) outputs += (outputs.empty() ? "{\"id\":\"" : ",{\"id\":\"") + s.id + "\"," + numbers(s) + "}";
            std::fprintf(log, "{\"t\":%.3f,%s,\"decoders\":%d,\"outputs\":[%s]}\n", (t - begun) / 1000.0, numbers(all[0]).c_str(), shared.videos.decoding(), outputs.c_str());
            std::fflush(log);
        }
    }
    timeEndPeriod(1);
    if (log) std::fclose(log);
    return code;
}
