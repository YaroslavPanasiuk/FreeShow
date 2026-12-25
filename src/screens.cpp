#include "screens.h"
#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;

bool Shared::copiesFor(const std::string& path, int video, const void* output, double seconds) {
    std::lock_guard g(m);
    std::erase_if(claims, [&](auto& c) { return seconds - c.second.seconds > 5; });
    Claim& c = claims[path];
    if (c.output && c.output != output && video <= c.video && seconds - c.seconds < 0.5) return false;
    c = {video, output, seconds};
    return true;
}

void Shared::tell(const std::string& what, const std::string& message) {
    std::fprintf(stderr, "fsengine: %s: %s\n", what.c_str(), message.c_str());
    if (link) link->send(errorText(what, message));
}

Screen::Screen(Shared& s, const OutputMsg& w, std::wstring d, bool a) : wish(w), shared(s), display(std::move(d)), atOnce(a) {
    thread = std::thread([this] {
        SetThreadDescription(GetCurrentThread(), wide("output " + wish.id).c_str());
        run();
        ended = true;
    });
}

Screen::~Screen() {
    end();
    thread.join();
}

void Screen::post(Item item) {
    std::lock_guard g(m);
    if (!ended) inbox.push_back(std::move(item));
}

std::optional<ScreenStats> Screen::report() {
    std::lock_guard g(m);
    return answer;
}

void Screen::run() {
    std::string error;
    // the window belongs to the thread that opens it
    if (!wish.screen) output = Output::open(shared.device, wish.width, wish.height, wish.fps);
    else {
        const std::wstring name = display.empty() ? displayAt(wish.x, wish.y) : display;
        if (name.empty()) error = "no screen at " + std::to_string(wish.x) + "," + std::to_string(wish.y);
        else output = Output::open(shared.device, name, atOnce, error);
    }
    for (auto& c : copiers)
        if (output && !(c.pictures = Pictures::create(shared.device, error))) output.reset();
    if (!output) {
        std::fprintf(stderr, "fsengine: %s: %s\n", wish.id.c_str(), error.c_str());
        if (shared.link && !shared.device.lost()) shared.link->send(outputErrorText(wish.id, error));
        return;
    }
    const OutputStats& o = output->stats();
    std::printf("fsengine: %s, %s, %dx%d at %.3f Hz\n", wish.id.c_str(), shared.device.name.c_str(), o.width, o.height, o.refreshHz);
    std::fflush(stdout);
    layers = std::make_unique<Layers>(shared.device, shared.videos);
    text = std::make_unique<TextLayer>(shared.device);
    if (shared.frames) sending = std::make_unique<Sending>(shared.device, *shared.frames);
    output->run(*this);
    sending.reset();
    layers.reset();
    text.reset();
    for (auto& c : copiers) c.pictures.reset();
    output.reset();
}

void Screen::take(Item& item, double seconds) {
    std::string error;
    if (std::holds_alternative<Hello>(item)) told = false;
    else if (auto* s = std::get_if<Scene>(&item)) {
        fill = s->scene.fill;
        sceneKnown = true;
        layers->scene(s->scene, s->players, seconds);
    } else if (auto* a = std::get_if<AlphaMsg>(&item)) layers->alpha(*a, seconds);
    else if (auto* p = std::get_if<PicturesMsg>(&item)) asked = p->width, every = p->every / 1000.0;
    else if (auto* f = std::get_if<FramesMsg>(&item)) {
        if (sending) sending->want(*f, output->refreshHz());
    } else if (auto* d = std::get_if<FrameDoneMsg>(&item)) {
        if (sending) sending->done(*d);
    } else if (std::holds_alternative<NewReader>(item)) {
        if (sending) sending->newReader();
    } else if (auto* t = std::get_if<Text>(&item)) {
        lastText = GetTickCount64();
        if (text->take(t->sender, t->text.handle, t->text.seq, error)) return;
        std::fprintf(stderr, "fsengine: %s: text: %s\n", wish.id.c_str(), error.c_str());
        if (shared.link) shared.link->send(textDoneText(wish.id, t->text.seq, error));
    } else {
        ScreenStats now{wish.id, output->stats(), layers->counters, layers->decoder(), copied};
        if (sending) std::tie(now.sent, now.leftOut) = sending->counts();
        output->resetLongest();
        std::lock_guard g(m);
        answer = std::move(now);
    }
}

bool Screen::prepare(int64_t refresh, double seconds) {
    if (ending) return false;
    refreshNow = refresh;
    secondsNow = seconds;
    std::deque<Item> items;
    {
        std::lock_guard g(m);
        items.swap(inbox);
    }
    for (Item& i : items) take(i, seconds);

    Link* link = shared.link;
    const ULONGLONG t = GetTickCount64();
    for (int64_t seq : text->finished())
        if (link) link->send(textDoneText(wish.id, seq, ""));
    if (sending) sending->poll();
    copies();
    frames = &layers->frames(refresh, seconds, output->refreshHz());

    if (!atOnce && !complete) {
        const int newest = layers->newest();
        const auto video = std::find_if(frames->begin(), frames->end(), [&](auto& l) { return l.id == newest && l.frame; });
        const bool none = sceneKnown && layers->empty();
        if (!videoSince && (none || video != frames->end())) videoSince = t;
        const bool full = none || (video != frames->end() && video->alpha > 0.99);
        if (videoSince) complete = (full && lastText && t - lastText > 300) || t - videoSince > 3000;
        if (complete) output->reveal();
    }
    if (link && !told && output->visible() && link->connected()) {
        told = true;
        link->send(shownText(wish.id));
    }
    std::string error;
    if (int video; layers->takeError(error, video)) {
        std::fprintf(stderr, "fsengine: video: %s\n", error.c_str());
        if (link && !shared.device.lost()) link->send(videoErrorText(video, error));
    }
    if (sending && sending->takeError(error)) shared.tell("frames", error);
    for (int id : layers->takeStarted())
        if (link) link->send(playingText(wish.id, id));
    // while its screen is away, a refresh can come twice
    if (sending && told && refresh != chosen) sending->choose(refresh, seconds, layers->beat());
    chosen = refresh;
    return true;
}

// the small copies that have arrived
void Screen::copies() {
    for (auto& c : copiers) {
        auto copy = c.pictures->ready();
        if (!c.video) c.pictures->want(0);
        if (!copy || !c.video) continue;
        copied++;
        if (shared.pictures) shared.pictures->sendBytes(pictureBytes(*copy));
    }
}

void Screen::draw(ID3D11RenderTargetView* target, int width, int height) {
    std::vector<VideoLayer> videos;
    for (auto& l : *frames) videos.push_back({l.frame.get(), l.alpha, *l.look, l.over.get(), l.overAlpha});
    shared.renderer.draw(target, width, height, videos, text->view(), fill);
    if (needed()) sending->take(target);

    const auto shows = [&](const Drawn& l) {
        if (!l.frame || !l.video) return false;
        // of two with the same path the newer one counts
        return std::none_of(frames->begin(), frames->end(), [&](auto& o) { return o.id > l.id && o.frame && *o.path == *l.path; });
    };
    for (auto& c : copiers)
        if (std::none_of(frames->begin(), frames->end(), [&](auto& l) { return l.video == c.video && shows(l); })) c.video = 0;
    for (auto l = frames->rbegin(); l != frames->rend(); ++l) {
        if (!shows(*l)) continue;
        auto c = std::find_if(copiers.begin(), copiers.end(), [&](auto& c) { return c.video == l->video; });
        if (!shared.copiesFor(*l->path, l->video, this, secondsNow)) {
            if (c != copiers.end()) c->video = 0;
            continue;
        }
        if (c == copiers.end()) c = std::find_if(copiers.begin(), copiers.end(), [](auto& c) { return !c.video; });
        if (c == copiers.end()) continue;
        c->video = l->video;
        const int always = shared.copiesAlways;
        c->pictures->want(always ? always : shared.pictures && shared.pictures->connected() ? asked : 0, always ? Pictures::EVERY : every);
        c->pictures->take(*l->frame, *l->path, secondsNow);
    }
}

Screens::~Screens() {
    for (auto& s : screens) s->end(); // all at once, then wait
    screens.clear();
    ending.clear();
}

Screen* Screens::find(const std::string& id) {
    for (auto& s : screens)
        if (s->wish.id == id) return s.get();
    return nullptr;
}

void Screens::share(Screen& s) {
    FramesMsg own;
    for (auto& stream : streams.streams)
        if (stream.output == s.wish.id) own.streams.push_back(stream);
    s.post(std::move(own));
}

void Screens::want(const OutputsMsg& wish) {
    std::erase_if(ending, [](auto& e) { return e.wait_for(0s) == std::future_status::ready; });
    // one that changed is a new one and starts empty
    for (auto& s : screens) {
        if (std::find(wish.outputs.begin(), wish.outputs.end(), s->wish) != wish.outputs.end()) continue;
        s->end();
        ending.push_back(std::async(std::launch::async, [old = std::move(s)]() mutable { old.reset(); }));
    }
    std::erase(screens, nullptr);
    for (auto& w : wish.outputs) {
        if (find(w.id)) continue;
        screens.push_back(std::make_unique<Screen>(shared, w));
        screens.back()->post(pictures);
        share(*screens.back());
    }
}

void Screens::take(Message& message, DWORD sender) {
    const auto to = [&](const std::string& id, Screen::Item item) {
        if (Screen* s = find(id)) s->post(std::move(item));
        else shared.tell("message", "no output " + id);
    };
    if (auto* o = std::get_if<OutputsMsg>(&message)) want(*o);
    else if (auto* s = std::get_if<SceneMsg>(&message)) {
        auto players = shared.videos.players(*s); // now, so that a clock that follows finds them
        to(s->output, Screen::Scene{*s, std::move(players)});
    } else if (auto* a = std::get_if<AlphaMsg>(&message)) to(a->output, *a);
    else if (auto* c = std::get_if<ClockMsg>(&message)) shared.videos.clock(*c);
    else if (auto* t = std::get_if<TextMsg>(&message)) to(t->output, Screen::Text{*t, sender});
    else if (auto* p = std::get_if<PicturesMsg>(&message)) {
        pictures = *p;
        for (auto& one : screens) one->post(pictures);
    } else if (auto* f = std::get_if<FramesMsg>(&message)) {
        streams = *f;
        for (auto& one : screens) share(*one);
    } else if (auto* d = std::get_if<FrameDoneMsg>(&message)) {
        for (auto& one : screens) one->post(*d);
    } else if (auto* h = std::get_if<Hello>(&message)) {
        for (auto& one : screens) one->post(*h);
    }
}

void Screens::newReader() {
    for (auto& s : screens) s->post(Screen::NewReader{});
}

bool Screens::running() const {
    return std::any_of(screens.begin(), screens.end(), [](auto& s) { return s->running(); });
}

std::vector<std::pair<std::string, int>> Screens::idle() const {
    std::vector<std::pair<std::string, int>> all;
    for (auto& s : screens)
        if (s->running()) all.emplace_back(s->wish.id, s->idle());
    return all;
}

void Screens::askReports() {
    for (auto& s : screens) s->clearReport(), s->post(Screen::Report{});
}

bool Screens::reports(std::vector<ScreenStats>& out) {
    out.clear();
    bool all = true;
    for (auto& s : screens) {
        auto r = s->report();
        if (r) out.push_back(std::move(*r));
        else if (s->running()) all = false;
    }
    return all;
}
