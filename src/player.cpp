#include "player.h"
#include <algorithm>
#include <chrono>
#include <cmath>

using namespace std::chrono_literals;

namespace {
constexpr double FROM_START = 0.5; // a video asked for at most this much later still starts with its first frame
constexpr double IN_STEP = 0.06;   // picture and sound may be this far apart
constexpr double TOO_FAR = 0.5;    // too much to catch up with single frames
constexpr int CORRECT_EVERY = 5;   // frames

template <class T> bool done(const std::future<T>& f) { return f.wait_for(0s) == std::future_status::ready; }
}

Closing::~Closing() = default; // waits for each of them

void Closing::add(std::unique_ptr<Decoder> decoder, std::shared_ptr<VideoFrame> last) {
    if (!decoder && !last) return;
    std::lock_guard g(m);
    std::erase_if(running, [](auto& f) { return done(f); });
    running.push_back(std::async(std::launch::async, [d = std::move(decoder), f = std::move(last)]() mutable {
        d.reset();
        f.reset();
    }));
}

void Closing::add(std::future<Opened> opening) {
    if (!opening.valid()) return;
    std::lock_guard g(m);
    std::erase_if(running, [](auto& f) { return done(f); });
    running.push_back(std::async(std::launch::async, [o = std::move(opening)]() mutable { o.get().decoder.reset(); }));
}

Player::Player(Device& device, Closing& c, const VideoMsg& v) : id(v.id), path(v.path), closing(c), paused(v.paused), loop(v.loop), sound(v.sound) {
    Decoder::Start start{v.time, !v.paused, std::chrono::steady_clock::now()};
    if (!v.paused && v.time < FROM_START) start = {};
    soundTime = v.time;
    soundNew = true;
    opening = std::async(std::launch::async, [&device, p = wide(v.path), start, loop = v.loop] {
        Opened o;
        o.decoder = Decoder::open(device, p, o.error, start, loop);
        return o;
    });
}

Player::~Player() {
    closing.add(std::move(opening));
    closing.add(std::move(decoder), std::move(newest));
}

void Player::join(View& v) {
    std::lock_guard g(m);
    v.run = v.jump = v.next = -1;
    v.pace.reset();
    views.push_back(&v);
}

void Player::leave(View& v) {
    std::lock_guard g(m);
    std::erase(views, &v);
}

bool Player::decoding() const {
    std::lock_guard g(m);
    return decoder || opening.valid();
}

DecoderStats Player::stats() const {
    std::lock_guard g(m);
    return decoder ? decoder->stats() : DecoderStats{};
}

bool Player::takeError(std::string& text) {
    std::lock_guard g(m);
    if (error.empty()) return false;
    text = std::exchange(error, "");
    return true;
}

void Player::seek(double at) {
    const Decoder::Start to{at, !paused, std::chrono::steady_clock::now()};
    if (decoder) decoder->seek(to.at, to.moving, to.since);
    else later = to;
    waiting = true;
    correcting = false;
}

void Player::clock(const ClockMsg& c) {
    std::lock_guard g(m);
    const bool resumed = paused && !c.paused, stopped = !paused && c.paused, looped = !loop && c.loop;
    paused = c.paused;
    loop = c.loop;
    sound = c.sound;
    soundTime = c.time;
    soundNew = true;
    const bool ended = decoder && decoder->stats().ended; // before the loop is switched on, which wakes the decoder
    if (decoder) decoder->setLoop(loop);
    if (c.jump) seek(c.time);
    else if (looped && ended) seek(0);
    else if (stopped && waiting && newest) seek(c.time); // the jump under way aims at a moving time
    if (resumed) restart = true;
}

// The others keep step with this one. The fastest screen leads, because it never has to leave out a frame.
const View* Player::leader(const View& asking, double seconds) const {
    const View* best = nullptr;
    for (const View* v : views)
        if (v->run == run && v->pace && (v == &asking || std::abs(seconds - v->asked) < 0.5) && (!best || v->hz > best->hz)) best = v;
    return best;
}

void Player::followSound(View& v, double seconds) {
    if (soundNew) soundAt = seconds;
    soundNew = false;
    if (!sound || paused || waiting || !v.held || v.run != run || !decoder) return;
    const ClipInfo clip = decoder->info();
    if (!clip.hasSound) return;
    const double length = clip.frames / clip.fps;
    double off = soundTime + (seconds - soundAt) - v.held->time; // more than 0: the picture is late
    if (loop && length > 0) off = std::remainder(off, length);
    else if (decoder->stats().ended) return;
    v.counters.behindSound = off;
    if (std::abs(off) > TOO_FAR) {
        if (seconds - soughtAt < 2) return;
        soughtAt = seconds;
        double to = soundTime + (seconds - soundAt);
        if (loop && length > 0) to = std::fmod(to, length);
        seek(to);
        return;
    }
    if (std::abs(off) > IN_STEP) correcting = true;
    else if (std::abs(off) < 1 / clip.fps) correcting = false;
    if (!correcting || sinceCorrection < CORRECT_EVERY) return;
    sinceCorrection = 0;
    base += off > 0 ? 1 : -1;
}

void Player::begin(double seconds, double refreshHz, int64_t frame) {
    run++;
    zero = seconds + FrameClock(decoder->info().fps, refreshHz).head();
    base = frame;
    restart = false;
}

std::shared_ptr<VideoFrame> Player::frameFor(View& v, int64_t refresh, double seconds, double refreshHz) {
    std::lock_guard g(m);
    v.rhythm = {};
    if (opening.valid() && done(opening)) {
        Opened o = opening.get();
        decoder = std::move(o.decoder);
        if (!decoder) error = o.error + " (" + path + ")";
        else {
            decoder->setLoop(loop);
            if (later) decoder->seek(later->at, later->moving, later->since);
        }
        later.reset();
    }
    v.hz = refreshHz;
    v.asked = seconds;
    const View* lead = leader(v, seconds);
    if (!lead || lead == &v) followSound(v, seconds);
    if (!decoder) return nullptr;

    const DecoderStats s = decoder->stats();
    if (!s.error.empty() && !failed) {
        failed = true;
        error = s.error + " (" + path + ")";
    }
    if (waiting) {
        if (s.queued < 3 && !(s.ended && s.queued)) return nullptr; // ready to run without a gap
        auto first = decoder->frameAt(0);
        if (!first) return nullptr; // the card has not finished it yet
        waiting = false;
        newest = first;
        next = 1;
        jumps++;
        begin(seconds, refreshHz, 0);
        restart = paused; // a still picture after a jump: the pace starts when the video does
    }
    if (paused) {
        v.jump = jumps;
        v.next = newest->index + 1;
        return newest; // the same one on all screens
    }
    if (restart) begin(seconds, refreshHz, next);
    if (v.run != run) {
        lead = leader(v, seconds);
        v.run = run;
        v.pace.emplace(decoder->info().fps, refreshHz);
        v.zeroRefresh = refresh;
        if (v.jump != jumps) v.next = -1;
        else v.pace->startWith(v.next - base);
        if (seconds - zero < 0.1 && v.next < 0) v.pace->startWith(0); // together with the others
        v.jump = jumps;
    } else lead = leader(v, seconds);
    std::optional<Behind> keep;
    if (lead && lead != &v) keep = lead->pace->behind();
    int64_t due = base + std::max<int64_t>(0, v.pace->frameFor(refresh - v.zeroRefresh, seconds - zero, keep));
    due = std::max(due, v.next - 1); // never back
    v.rhythm = v.pace->beat();
    auto frame = decoder->frameAt(due);
    if (!frame) return nullptr;
    if (frame->index < v.next) v.counters.repeated++;
    else {
        if (v.next >= 0) v.counters.skipped += frame->index - v.next;
        v.counters.shown++;
        if (!lead || lead == &v) sinceCorrection++;
    }
    if (frame->index < due && !s.ended) v.counters.late++;
    v.next = frame->index + 1;
    if (v.next > next) next = v.next, newest = frame;
    return frame;
}

View::View(std::shared_ptr<Player> p, Closing& c, PlayerCounters& n) : closing(c), counters(n) { turnTo(std::move(p)); }

View::~View() {
    turnTo(nullptr);
    closing.add(nullptr, std::move(held));
}

void View::turnTo(std::shared_ptr<Player> other) {
    if (player) player->leave(*this);
    player = std::move(other);
    rhythm = {};
    if (player) player->join(*this);
}

std::shared_ptr<VideoFrame> View::frameFor(int64_t refresh, double seconds, double refreshHz) {
    if (player)
        if (auto frame = player->frameFor(*this, refresh, seconds, refreshHz)) held = std::move(frame);
    return held;
}

bool View::takeStarted() {
    if (!held || told) return false;
    return told = true;
}

std::map<int, std::shared_ptr<Player>> Videos::players(const SceneMsg& s) {
    std::map<int, std::shared_ptr<Player>> out;
    std::lock_guard g(m);
    std::erase_if(running, [](auto& r) { return r.second.expired(); });
    for (const VideoMsg& v : s.videos) {
        auto player = running[v.id].lock();
        if (!player || player->path != v.path) running[v.id] = player = std::make_shared<Player>(device, closing, v);
        out[v.id] = std::move(player);
    }
    return out;
}

void Videos::clock(const ClockMsg& c) {
    std::shared_ptr<Player> player;
    {
        std::lock_guard g(m);
        const auto found = running.find(c.id);
        if (found != running.end()) player = found->second.lock();
    }
    if (player) player->clock(c);
}

int Videos::decoding() {
    std::vector<std::shared_ptr<Player>> all;
    {
        std::lock_guard g(m);
        for (auto& [id, r] : running)
            if (auto p = r.lock()) all.push_back(std::move(p));
    }
    return (int)std::count_if(all.begin(), all.end(), [](auto& p) { return p->decoding(); });
}
