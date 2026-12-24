#include "layers.h"
#include <algorithm>

Layers::Layer* Layers::find(int id) {
    for (auto& l : layers)
        if (l.id == id) return &l;
    return nullptr;
}

void Layers::scene(const SceneMsg& s, double seconds) {
    drawn.clear();
    std::vector<Layer> now;
    for (const LayerMsg& m : s.layers) {
        Layer* known = find(m.id);
        if (known && known->path == m.path && known->player) {
            known->fade.set(s.at, m.alpha, seconds);
            known->until = 1e18;
            now.push_back(std::move(*known));
            known->player = nullptr;
        } else now.push_back({m.id, m.path, Fade(m.alpha), nullptr, 0});
    }
    // the fade is shown a moment later than reported, so the others stay for that long where they were
    for (size_t i = 0; i < layers.size(); i++) {
        Layer& old = layers[i];
        if (!old.player) continue;
        size_t at = 0;
        for (size_t k = 0; k < now.size(); k++)
            if (i && now[k].id == layers[i - 1].id) at = k + 1;
        old.until = std::min(old.until, seconds + Fade::DELAY);
        const int id = old.id;
        if (std::any_of(now.begin(), now.end(), [&](auto& l) { return l.id == id; })) continue; // the number means another file now
        now.insert(now.begin() + at, std::move(old));
    }
    layers = std::move(now);
    for (Layer& l : layers) {
        if (l.player) continue;
        if (decoding() >= DECODING) {
            Layer* oldest = nullptr;
            for (Layer& o : layers)
                if (o.player && o.player->decoding() && (!oldest || o.order < oldest->order)) oldest = &o;
            oldest->player->freeze();
        }
        const auto m = std::find_if(s.layers.begin(), s.layers.end(), [&](auto& m) { return m.id == l.id; });
        l.player = std::make_unique<Player>(device, closing, counters, *m);
        l.order = ++orders;
    }
}

void Layers::alpha(const AlphaMsg& a, double seconds) {
    for (auto& [id, value] : a.values)
        if (Layer* l = find(id)) l->fade.set(a.at, value, seconds);
}

void Layers::clock(const ClockMsg& c, double) {
    if (Layer* l = find(c.id)) l->player->clock(c);
}

const std::vector<Drawn>& Layers::frames(int64_t refresh, double seconds, double refreshHz) {
    drawn.clear();
    std::erase_if(layers, [&](const Layer& l) { return l.until <= seconds; });
    for (Layer& l : layers) drawn.push_back({l.id, l.player->frameFor(refresh, seconds, refreshHz), l.fade.value(seconds), &l.path});
    return drawn;
}

std::vector<int> Layers::takeStarted() {
    std::vector<int> ids;
    for (Layer& l : layers)
        if (l.player->takeStarted()) ids.push_back(l.id);
    return ids;
}

bool Layers::takeError(std::string& text, int& id) {
    for (Layer& l : layers) {
        if (l.player->error.empty()) continue;
        text = std::move(l.player->error);
        l.player->error.clear();
        id = l.id;
        return true;
    }
    return false;
}

int Layers::decoding() const {
    return (int)std::count_if(layers.begin(), layers.end(), [](const Layer& l) { return l.player && l.player->decoding(); });
}

int Layers::newest() const {
    const auto l = std::max_element(layers.begin(), layers.end(), [](auto& a, auto& b) { return a.order < b.order; });
    return l == layers.end() ? 0 : l->id;
}

Beat Layers::beat() const {
    const auto l = std::max_element(layers.begin(), layers.end(), [](auto& a, auto& b) { return a.order < b.order; });
    return l == layers.end() ? Beat{} : l->player->beat();
}

DecoderStats Layers::decoder() const {
    const auto l = std::max_element(layers.begin(), layers.end(), [](auto& a, auto& b) { return a.order < b.order; });
    return l == layers.end() ? DecoderStats{} : l->player->stats();
}
