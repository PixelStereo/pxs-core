#include <pxs/core/animation/animation.h>

#include <algorithm>
#include <cmath>

namespace pxs::core::animation {

std::vector<std::string> Track::drivenPaths() const
{
    if (isPoint()) {
        std::vector<std::string> paths;
        for (std::size_t c = 0; c < 2; ++c)
            if (axes[c].enabled) paths.push_back(path + (c ? "/y" : "/x"));
        return paths;
    }
    if (color) return {path + "/r", path + "/g", path + "/b"};
    return {path};
}

bool Track::drives(const std::string &p) const
{
    if (p == path) return true;
    if (!color && !isPoint()) return false;
    const auto paths = drivenPaths();
    return std::find(paths.begin(), paths.end(), p) != paths.end();
}

void sortKeys(Track &track)
{
    std::stable_sort(track.keys.begin(), track.keys.end(), [](const timeline::Key &a, const timeline::Key &b) { return a.t < b.t; });
    if (!track.isPoint()) return;
    for (std::size_t c = 0; c < 2; ++c) {
        Track &axis = track.axes[c];
        axis.axes.clear();
        axis.color = false;
        axis.holder = track.holder;
        axis.path = track.path + (c ? "/y" : "/x");
        sortKeys(axis);
    }
}

void keepCaptured(std::vector<Track> &edited, const std::vector<Track> &playing)
{
    for (Track &t : edited) {
        t.captured = timeline::kNoValue;
        t.capturedRgb = timeline::kNoColor;
        for (Track &axis : t.axes) axis.captured = timeline::kNoValue;
        for (const Track &was : playing) { // two tracks of one target read the same value, if they read it
            if (was.holder != t.holder || was.path != t.path || was.color != t.color || was.isPoint() != t.isPoint()) continue;
            if (std::isfinite(was.captured)) t.captured = was.captured;
            if (std::isfinite(was.capturedRgb[0])) t.capturedRgb = was.capturedRgb;
            if (!t.isPoint()) continue;
            for (std::size_t c = 0; c < 2; ++c)
                if (std::isfinite(was.axes[c].captured)) t.axes[c].captured = was.axes[c].captured;
        }
    }
}

Sink::~Sink() = default;
bool Sink::currentNumber(std::uint64_t, const std::string &, double *) const { return false; }
bool Sink::currentColor(std::uint64_t, const std::string &, std::array<double, 3> *) const { return false; }
void Sink::eventFired(std::uint64_t, std::uint64_t, const std::string &) {}

std::set<std::uint64_t> referencedHolders(const std::vector<Animation> &animations)
{
    std::set<std::uint64_t> out;
    for (const Animation &a : animations)
        for (const Track &t : a.tracks)
            if (t.holder) out.insert(t.holder);
    return out;
}

} // namespace pxs::core::animation
