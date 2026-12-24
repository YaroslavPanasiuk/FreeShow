#include "sending.h"
#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;

Sending::~Sending() {
    for (auto& s : streams) end(s);
    ending.clear(); // waits for them
}

void Sending::end(Stream& s) {
    if (s.frames) given += s.frames->given, leftOut += s.frames->leftOut;
    ending.push_back(std::async(std::launch::async, [f = std::move(s.frames), o = std::move(s.opening)]() mutable {
        if (o.valid()) o.get();
        f.reset();
    }));
}

void Sending::want(const FramesMsg& wish, double screenHz) {
    std::erase_if(ending, [](auto& e) { return e.wait_for(0s) == std::future_status::ready; });
    std::vector<Stream> next;
    for (const StreamMsg& w : wish.streams) {
        const auto old = std::find_if(streams.begin(), streams.end(), [&](auto& s) { return s.wish.id == w.id && s.wish.width == w.width && s.wish.height == w.height; });
        if (old == streams.end()) {
            next.push_back({w, FramePick(w.fps, screenHz)});
            next.back().opening = std::async(std::launch::async, [this, w] {
                Opened o;
                o.frames = Frames::create(device, w, [l = link.get()](const std::string& text) { l->send(text); }, o.error);
                return o;
            });
            continue;
        }
        // another rate needs no new memory
        if (old->wish.fps != w.fps) {
            old->wish = w;
            old->pick = FramePick(w.fps, screenHz);
            if (old->frames) announce(*old);
        }
        next.push_back(std::move(*old));
        streams.erase(old);
    }
    for (auto& s : streams) end(s);
    streams = std::move(next);
}

void Sending::announce(const Stream& s) { link->send(s.frames->announcement(s.wish.fps)); }

void Sending::listen() {
    Link::Line line;
    while (link->next(line)) {
        std::string wrong;
        const auto message = parseMessage(line.text, wrong);
        if (!message) error = wrong;
        else if (std::holds_alternative<Hello>(*message)) {
            // a new reader has nothing to give back
            for (auto& s : streams)
                if (s.frames) s.frames->allDone(), announce(s);
        } else if (auto* d = std::get_if<FrameDoneMsg>(&*message)) {
            for (auto& s : streams)
                if (s.frames && s.wish.id == d->id) s.frames->done(d->slot);
        }
    }
    for (auto& s : streams) {
        if (!s.opening.valid() || s.opening.wait_for(0s) != std::future_status::ready) continue;
        Opened o = s.opening.get();
        s.frames = std::move(o.frames);
        if (s.frames) announce(s);
        else error = o.error;
    }
}

void Sending::take(ID3D11RenderTargetView* target, int64_t refresh, double seconds, const Beat& video) {
    ComPtr<ID3D11Texture2D> picture;
    for (auto& s : streams) {
        if (!s.pick.due(refresh, seconds, video) || !s.frames || !link->connected()) continue;
        if (!picture) {
            ComPtr<ID3D11Resource> resource;
            target->GetResource(&resource);
            if (FAILED(resource.As(&picture))) return;
        }
        s.frames->take(picture.Get());
    }
}

ID3D11RenderTargetView* Sending::spare(int width, int height) {
    D3D11_TEXTURE2D_DESC desc{};
    if (spareTexture) spareTexture->GetDesc(&desc);
    if ((int)desc.Width == width && (int)desc.Height == height) return spareView.Get();
    desc = {(UINT)width, (UINT)height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    spareView.Reset();
    if (FAILED(device.d3d->CreateTexture2D(&desc, nullptr, spareTexture.ReleaseAndGetAddressOf())) || FAILED(device.d3d->CreateRenderTargetView(spareTexture.Get(), nullptr, &spareView))) return nullptr;
    return spareView.Get();
}

std::pair<int64_t, int64_t> Sending::counts() const {
    std::pair n{given, leftOut};
    for (auto& s : streams)
        if (s.frames) n.first += s.frames->given, n.second += s.frames->leftOut;
    return n;
}

bool Sending::takeError(std::string& text) {
    if (error.empty()) return false;
    text = std::exchange(error, "");
    return true;
}
