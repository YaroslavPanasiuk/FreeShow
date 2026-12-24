#include "player.h"
#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;

Player::~Player() {
    if (opening.valid()) opening.wait();
}

void Player::retire(std::unique_ptr<Decoder> old) {
    if (!old) return;
    std::erase_if(retiring, [](auto& f) { return f.wait_for(0s) == std::future_status::ready; });
    retiring.push_back(std::async(std::launch::async, [d = std::move(old)]() mutable { d.reset(); }));
}

void Player::begin() {
    openAgain = false;
    opening = std::async(std::launch::async, [this, path = wide(*wanted)] {
        Opened o;
        o.decoder = Decoder::open(device, path, o.error);
        return o;
    });
}

void Player::show(std::optional<std::string> path) {
    if (path == wanted) {
        announce = playing && !coming && !opening.valid(); // whoever asks again wants to know too
        return;
    }
    announce = false;
    wanted = std::move(path);
    retire(std::move(coming));
    if (!wanted) {
        retire(std::move(playing));
        openAgain = false;
        return;
    }
    if (opening.valid()) openAgain = true; // finish the one in progress first
    else begin();
}

bool Player::takeError(std::string& text) {
    if (error.empty()) return false;
    text = std::move(error);
    error.clear();
    return true;
}

bool Player::takePlaying(std::string& path) {
    if (!announce || !wanted) return false;
    announce = false;
    path = *wanted;
    return true;
}

std::optional<DecoderStats> Player::decoder() const {
    if (!playing) return std::nullopt;
    return playing->stats();
}

std::shared_ptr<VideoFrame> Player::frameFor(int64_t refresh, double seconds, double refreshHz) {
    if (opening.valid() && opening.wait_for(0s) == std::future_status::ready) {
        Opened o = opening.get();
        if (openAgain && wanted) {
            retire(std::move(o.decoder));
            begin();
        } else if (!wanted) retire(std::move(o.decoder));
        else if (o.decoder) coming = std::move(o.decoder);
        else {
            // the old video would hide that the new one is missing
            error = o.error + " (" + *wanted + ")";
            retire(std::move(playing));
        }
    }
    if (coming) {
        const DecoderStats s = coming->stats();
        if (!s.error.empty()) {
            error = s.error;
            retire(std::move(coming));
            retire(std::move(playing));
        } else if (s.queued >= 3) { // ready to run without a gap
            retire(std::move(playing));
            playing = std::move(coming);
            playingPath = *wanted;
            clock.emplace(playing->info().fps, refreshHz);
            zeroRefresh = refresh;
            zeroSeconds = seconds;
            lastIndex = -1;
            reported = false;
            announce = true;
        }
    }
    if (!playing) return nullptr;

    const int64_t due = std::max<int64_t>(0, clock->frameFor(refresh - zeroRefresh, seconds - zeroSeconds));
    auto frame = playing->frameAt(due);
    const DecoderStats s = playing->stats();
    if (!s.error.empty() && !reported) {
        reported = true;
        error = s.error;
    }
    if (!frame) return nullptr;
    if (frame->index < due) late++;
    if (frame->index == lastIndex) repeated++;
    else {
        if (lastIndex >= 0) skipped += frame->index - lastIndex - 1;
        shown++;
    }
    lastIndex = frame->index;
    return frame;
}
