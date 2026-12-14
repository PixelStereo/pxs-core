#include <pxs/core/animation/host.h>

namespace pxs::core::animation {

void Host::waveAround(std::uint64_t holder, const std::string &path, double *center, double *amplitude) const
{
    double lo = 0, hi = 1;
    for (const tree::ParamInfo &p : animatableParams(holder))
        if (p.path == path) lo = p.min, hi = p.max;
    *center = (lo + hi) / 2;
    *amplitude = (hi - lo) / 2;
}

bool Host::parameterInfo(std::uint64_t holder, const std::string &path, tree::ParamInfo *info) const
{
    for (const tree::ParamInfo &p : animatableParams(holder))
        if (p.path == path) {
            *info = p;
            return true;
        }
    return false;
}

TrackModes Host::trackModes(std::uint64_t holder, const std::string &path) const
{
    tree::ParamInfo info;
    if (path.empty() || !parameterInfo(holder, path, &info)) return {};
    if (info.type == tree::ParamInfo::Type::Trigger) return {false, false};
    return {info.type != tree::ParamInfo::Type::Bool && info.type != tree::ParamInfo::Type::Choice, true};
}

} // namespace pxs::core::animation
