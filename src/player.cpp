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
    std::erase_if(running, [](auto& f) { return done(f); });
    running.push_back(std::async(std::launch::async, [d = std::move(decoder), f = std::move(last)]() mutable {
        d.reset();
        f.reset();
    }));
}

void Closing::add(std::future<Opened> opening) {
    if (!opening.valid()) return;
    std::erase_if(running, [](auto& f) { return done(f); });
    running.push_back(std::async(std::launch::async, [o = std::move(opening)]() mutable { o.get().decoder.reset(); }));
}

Player::Player(Device& device, Closing& c, PlayerCounters& n, const LayerMsg& l) : closing(c), counters(n), path(l.path), paused(l.paused), loop(l.loop), sound(l.sound) {
    Decoder::Start start{l.time, !l.paused, std::chrono::steady_clock::now()};
    if (!l.paused && l.time < FROM_START) start = {};
    soundTime = l.time;
    soundNew = true;
    opening = std::async(std::launch::async, [&device, p = wide(l.path), start, loop = l.loop] {
        Opened o;
        o.decoder = Decoder::open(device, p, o.error, start, loop);
        return o;
    });
}

Player::~Player() {
    closing.add(std::move(opening));
    closing.add(std::move(decoder), std::move(held));
}

void Player::freeze() {
    closing.add(std::move(opening));
    closing.add(std::move(decoder));
}

void Player::seek(double at) {
    const Decoder::Start to{at, !paused, std::chrono::steady_clock::now()};
    if (decoder) decoder->seek(to.at, to.moving, to.since);
    else later = to;
    waiting = true;
    correcting = false;
}

void Player::clock(const ClockMsg& c) {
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
    else if (stopped && waiting && started) seek(c.time); // the jump under way aims at a moving time
    if (resumed) restart = true;
}

bool Player::takeStarted() {
    if (!started || told) return false;
    return told = true;
}

void Player::followSound(double seconds) {
    if (soundNew) soundAt = seconds;
    soundNew = false;
    if (!sound || paused || waiting || !held || !decoder) return;
    const ClipInfo clip = decoder->info();
    if (!clip.hasSound) return;
    const double length = clip.frames / clip.fps;
    double off = soundTime + (seconds - soundAt) - held->time; // more than 0: the picture is late
    if (loop && length > 0) off = std::remainder(off, length);
    else if (decoder->stats().ended) return;
    counters.behindSound = off;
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

std::shared_ptr<VideoFrame> Player::frameFor(int64_t refresh, double seconds, double refreshHz) {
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
    followSound(seconds);
    if (!decoder) return held;

    const DecoderStats s = decoder->stats();
    if (!s.error.empty() && !failed) {
        failed = true;
        error = s.error + " (" + path + ")";
    }
    bool first = false;
    if (waiting) {
        if (s.queued < 3 && !(s.ended && s.queued)) return held; // ready to run without a gap
        waiting = false;
        restart = first = true;
        next = 0;
    }
    if (paused && !first) return held;
    if (restart) {
        restart = paused; // a still picture after a jump: the pace starts when the video does
        pace.emplace(decoder->info().fps, refreshHz);
        zeroRefresh = refresh;
        zeroSeconds = seconds;
        base = next;
    }
    const int64_t due = base + std::max<int64_t>(0, pace->frameFor(refresh - zeroRefresh, seconds - zeroSeconds));
    auto frame = decoder->frameAt(due);
    if (!frame) {
        if (first) waiting = true; // the card has not finished it yet
        return held;
    }
    if (frame == held) counters.repeated++;
    else {
        if (!first && frame->index > next) counters.skipped += frame->index - next;
        counters.shown++;
        sinceCorrection++;
    }
    if (frame->index < due && !s.ended) counters.late++;
    held = frame;
    next = frame->index + 1;
    started = true;
    return held;
}
