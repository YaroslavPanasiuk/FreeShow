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
constexpr double READY_BEFORE = 3; // seconds before it is needed the second decoder is opened
constexpr int READY = 3;           // frames in the queue: ready to run without a gap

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

Player::Player(Device& dev, Closing& c, const VideoMsg& v) : id(v.id), path(v.path), device(dev), closing(c), paused(v.paused), loop(v.loop), sound(v.sound), course(v.course) {
    Decoder::Start start = startAt(v.time);
    if (!v.paused && v.time < FROM_START && !course.from) start.at = 0, start.moving = false;
    if (!v.paused && course.from > 0 && std::abs(v.time - course.from) < FROM_START) start.at = course.from, start.moving = false;
    soundTime = v.time;
    soundNew = true;
    opening = std::async(std::launch::async, [&device = device, p = wide(v.path), start, loop = v.loop && !parted()] {
        Opened o;
        o.decoder = Decoder::open(device, p, o.error, start, loop);
        return o;
    });
}

Player::~Player() {
    closing.add(std::move(opening));
    closing.add(std::move(aheadOpening));
    closing.add(std::move(ahead), std::move(before));
    closing.add(std::move(decoder), std::move(newest.frame));
    closing.add(nullptr, std::move(newest.over));
}

Decoder::Start Player::startAt(double at) const { return {at, !paused, std::chrono::steady_clock::now(), course.speed, course.to > course.from ? course.to : 0}; }

double Player::endAt() const {
    const double length = decoder ? decoder->info().length : 0;
    return course.to > course.from && (!length || course.to < length) ? course.to : length;
}

// a start behind the end of the file does not count
double Player::fromAt() const {
    const double end = endAt();
    return !end || course.from < end ? course.from : 0;
}

double Player::softLength() const { return std::min(course.soft, (endAt() - fromAt()) / 2); }

double Player::period() const { return parted() ? endAt() - fromAt() - softLength() : decoder->info().frames / decoder->info().fps; }

bool Player::parted() const {
    return fromAt() > 0 || course.soft > 0 || (course.to > course.from && (!decoder || course.to < decoder->info().length));
}

void Player::rewind() {
    before = nullptr;
    aheadRuns = aheadSought = false;
    if (!ahead) return;
    Decoder::Start start = startAt(fromAt());
    start.moving = false;
    ahead->seek(start);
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
    const Decoder::Start to = startAt(at);
    if (decoder) decoder->setLoop(loop && !parted()), decoder->seek(to);
    else later = to;
    before = nullptr;
    if (aheadRuns || aheadSought) rewind();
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
    const bool faster = course.speed != c.course.speed;
    const bool otherPart = course.from != c.course.from || course.to != c.course.to || course.soft != c.course.soft;
    course = c.course;
    const bool ended = decoder && decoder->stats().ended; // before the loop is switched on, which wakes the decoder
    if (decoder) decoder->setLoop(loop && !parted());
    if (otherPart) rewind();
    if (c.jump || otherPart) seek(c.time);
    else if (looped && ended) seek(fromAt());
    else if (stopped && waiting && newest.frame) seek(c.time); // the jump under way aims at a moving time
    if (resumed || faster) restart = true;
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
    if (!sound || paused || waiting || !v.held.frame || v.run != run || !decoder) return;
    const ClipInfo clip = decoder->info();
    if (!clip.hasSound) return;
    const double length = period(), end = parted() ? endAt() : length;
    const double heard = soundTime + (seconds - soundAt) * course.speed;
    double off = heard - v.held.frame->time; // more than 0: the picture is late
    if (loop && length > 0) off = std::remainder(off, length);
    else if (decoder->stats().ended) return;
    off /= course.speed;
    v.counters.behindSound = off;
    if (std::abs(off) > TOO_FAR) {
        if (seconds - soughtAt < 2) return;
        soughtAt = seconds;
        seek(loop && length > 0 && heard >= end ? end - length + std::fmod(heard - end, length) : heard);
        return;
    }
    if (std::abs(off) > IN_STEP) correcting = true;
    else if (std::abs(off) < 1 / rate()) correcting = false;
    if (!correcting || sinceCorrection < CORRECT_EVERY) return;
    sinceCorrection = 0;
    base += off > 0 ? 1 : -1;
}

void Player::begin(double seconds, double refreshHz, int64_t frame) {
    run++;
    zero = seconds + FrameClock(rate(), refreshHz).head();
    base = frame;
    restart = false;
}

// The frame with this number, and near the end of a loop with two decoders what the second one gives.
Shown Player::pictureAt(int64_t due) {
    if (before && due <= before->index) return {before}; // this screen is a frame behind the one that changed over
    Shown p{decoder->frameAt(due)};
    if (!p.frame) return p;
    if (!loop || !parted()) {
        if (aheadRuns) rewind();
        return p;
    }
    const double end = endAt(), soft = softLength(), left = end - p.frame->time;
    if (!ahead && !aheadFailed && !aheadOpening.valid() && left < soft + READY_BEFORE * course.speed) {
        Decoder::Start start = startAt(fromAt());
        start.moving = false;
        aheadOpening = std::async(std::launch::async, [&device = device, path = wide(path), start] {
            Opened o;
            o.decoder = Decoder::open(device, path, o.error, start, false);
            return o;
        });
    }
    if (aheadOpening.valid() && done(aheadOpening)) {
        ahead = aheadOpening.get().decoder;
        aheadFailed = !ahead;
        rewind(); // the start may be another one by now
    }
    const DecoderStats own = decoder->stats();
    const bool atEnd = p.frame->index < due && own.ended && !own.queued;
    if (aheadFailed && atEnd) return seek(fromAt()), Shown{}; // with a pause, but it goes on
    if (!ahead) return p;
    const DecoderStats other = ahead->stats();
    const bool ready = other.queued >= READY || (other.ended && other.queued);
    if (soft > 0 && left <= soft && !aheadRuns) {
        // after a jump into the fade the second one has to be further on too
        if (!aheadSought && soft - left > 0.25) ahead->seek(startAt(fromAt() + soft - left));
        else if (ready) ahead->numberFrom(p.frame->index), aheadRuns = true;
        aheadSought = true;
    }
    if (atEnd && (aheadRuns || ready)) {
        if (!aheadRuns) ahead->numberFrom(due);
        std::swap(decoder, ahead);
        rewind();
        before = p.frame;
        auto after = decoder->frameAt(due);
        return after ? Shown{after} : p;
    }
    if (aheadRuns && soft > 0) {
        p.over = ahead->frameAt(due);
        p.overAlpha = p.over ? std::clamp(1 - left / soft, 0.0, 1.0) : 0;
    }
    return p;
}

Shown Player::frameFor(View& v, int64_t refresh, double seconds, double refreshHz) {
    std::lock_guard g(m);
    v.rhythm = {};
    if (opening.valid() && done(opening)) {
        Opened o = opening.get();
        decoder = std::move(o.decoder);
        if (!decoder) error = o.error + " (" + path + ")";
        else {
            decoder->setLoop(loop && !parted());
            if (later) decoder->seek(*later);
        }
        later.reset();
    }
    v.hz = refreshHz;
    v.asked = seconds;
    const View* lead = leader(v, seconds);
    if (!lead || lead == &v) followSound(v, seconds);
    if (!decoder) return {};

    const DecoderStats s = decoder->stats();
    if (!s.error.empty() && !failed) {
        failed = true;
        error = s.error + " (" + path + ")";
    }
    if (waiting) {
        if (s.queued < READY && !(s.ended && s.queued)) return {};
        auto first = decoder->frameAt(0);
        if (!first) return {}; // the card has not finished it yet
        waiting = false;
        newest = {first};
        next = 1;
        jumps++;
        begin(seconds, refreshHz, 0);
        restart = paused; // a still picture after a jump: the pace starts when the video does
    }
    if (paused) {
        v.jump = jumps;
        v.next = newest.frame->index + 1;
        return newest; // the same one on all screens
    }
    if (restart) begin(seconds, refreshHz, next);
    if (v.run != run) {
        lead = leader(v, seconds);
        v.run = run;
        v.pace.emplace(rate(), refreshHz);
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
    Shown shown = pictureAt(due);
    const auto& frame = shown.frame;
    if (!frame) return {};
    if (frame->index < v.next) v.counters.repeated++;
    else {
        if (v.next >= 0) v.counters.skipped += frame->index - v.next;
        v.counters.shown++;
        if (!lead || lead == &v) sinceCorrection++;
    }
    if (frame->index < due && !s.ended) v.counters.late++;
    v.next = frame->index + 1;
    if (v.next > next) next = v.next, newest = shown;
    return shown;
}

View::View(std::shared_ptr<Player> p, Closing& c, PlayerCounters& n) : closing(c), counters(n) { turnTo(std::move(p)); }

View::~View() {
    turnTo(nullptr);
    closing.add(nullptr, std::move(held.frame));
    closing.add(nullptr, std::move(held.over));
}

void View::turnTo(std::shared_ptr<Player> other) {
    if (player) player->leave(*this);
    player = std::move(other);
    rhythm = {};
    if (player) player->join(*this);
}

const Shown& View::frameFor(int64_t refresh, double seconds, double refreshHz) {
    if (player)
        if (Shown shown = player->frameFor(*this, refresh, seconds, refreshHz); shown.frame) held = std::move(shown);
    return held;
}

bool View::takeStarted() {
    if (!held.frame || told) return false;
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
