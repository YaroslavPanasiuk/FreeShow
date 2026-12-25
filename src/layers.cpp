#include "layers.h"
#include <algorithm>

Layers::Layer* Layers::find(int id) {
    for (auto& l : layers)
        if (l.id == id) return &l;
    return nullptr;
}

void Layers::scene(const SceneMsg& s, const std::map<int, std::shared_ptr<Player>>& players, double seconds) {
    drawn.clear();
    std::vector<Layer> now;
    for (const LayerMsg& m : s.layers) {
        const std::string& path = players.at(m.video)->path;
        Layer* known = find(m.id);
        if (known && known->path == path && known->view) {
            known->fade.set(s.at, m.alpha, seconds);
            known->until = 1e18;
            known->look = m.look;
            now.push_back(std::move(*known));
            known->view = nullptr;
            // this output goes its own way: the same file at another place
            if (now.back().video != m.video) now.back().video = m.video, now.back().view->turnTo(players.at(m.video));
        } else now.push_back({m.id, m.video, path, m.look, Fade(m.alpha), nullptr, 0});
    }
    // the fade is shown a moment later than reported, so the others stay for that long where they were
    for (size_t i = 0; i < layers.size(); i++) {
        Layer& old = layers[i];
        if (!old.view) continue;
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
        if (l.view) continue;
        if (decoding() >= DECODING) {
            Layer* oldest = nullptr;
            for (Layer& o : layers)
                if (o.view && o.view->video() && (!oldest || o.order < oldest->order)) oldest = &o;
            oldest->view->freeze();
        }
        l.view = std::make_unique<View>(players.at(l.video), videos.closing, counters);
        l.order = ++orders;
    }
}

void Layers::alpha(const AlphaMsg& a, double seconds) {
    for (auto& [id, value] : a.values)
        if (Layer* l = find(id)) l->fade.set(a.at, value, seconds);
}

const std::vector<Drawn>& Layers::frames(int64_t refresh, double seconds, double refreshHz) {
    drawn.clear();
    std::erase_if(layers, [&](const Layer& l) { return l.until <= seconds; });
    for (Layer& l : layers) {
        const Shown& s = l.view->frameFor(refresh, seconds, refreshHz);
        drawn.push_back({l.id, s.frame, l.fade.value(seconds), l.view->video() ? l.video : 0, &l.path, &l.look, s.over, s.overAlpha});
    }
    return drawn;
}

std::vector<int> Layers::takeStarted() {
    std::vector<int> ids;
    for (Layer& l : layers)
        if (l.view->takeStarted()) ids.push_back(l.id);
    return ids;
}

bool Layers::takeError(std::string& text, int& video) {
    for (Layer& l : layers) {
        if (!l.view->video() || !l.view->video()->takeError(text)) continue;
        video = l.video;
        return true;
    }
    return false;
}

int Layers::decoding() const {
    return (int)std::count_if(layers.begin(), layers.end(), [](const Layer& l) { return l.view && l.view->video(); });
}

int Layers::newest() const {
    const auto l = std::max_element(layers.begin(), layers.end(), [](auto& a, auto& b) { return a.order < b.order; });
    return l == layers.end() ? 0 : l->id;
}

Beat Layers::beat() const {
    const auto l = std::max_element(layers.begin(), layers.end(), [](auto& a, auto& b) { return a.order < b.order; });
    return l == layers.end() ? Beat{} : l->view->beat();
}

DecoderStats Layers::decoder() const {
    const auto l = std::max_element(layers.begin(), layers.end(), [](auto& a, auto& b) { return a.order < b.order; });
    return l == layers.end() || !l->view->video() ? DecoderStats{} : l->view->video()->stats();
}
