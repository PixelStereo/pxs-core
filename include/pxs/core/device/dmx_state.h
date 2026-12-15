#pragma once
#include <pxs/core/device/device.h>
#include <pxs/core/dmx/frame.h>

#include <array>
#include <cmath>
#include <list>
#include <set>
#include <unordered_map>

namespace pxs::core::device {

// A snapshot of the patch. Reconfigure after editing devices or outputs.
// Only surviving circuits retain their levels and their relative write order.
class DmxState {
public:
    using Id = std::uint64_t;
    using Frame = std::array<std::uint8_t, dmx::kChannelCount>;
    using Frames = std::map<std::pair<Id, int>, Frame>; // endpoint, universe
    DmxState() = default;
    DmxState(const DmxState &) = delete;
    DmxState &operator=(const DmxState &) = delete;

    void configure(const Registry &registry, const std::set<Id> &outputs)
    {
        m_fixtures.clear();
        m_frames.clear();
        for (const Device *d : registry.devices()) {
            if (d->kind != Kind::Dmx) continue;
            auto &fixture = m_fixtures[d->id];
            fixture.device = *d;
            for (const auto &patch : d->patches)
                if (patch.direction == Direction::Out && outputs.count(patch.endpoint))
                    m_frames.try_emplace({patch.endpoint, patch.universe});
            // Small fixtures have cheap linear scans and need no extra table.
            if (d->addresses.size() >= 32)
                for (std::size_t i = 0; i < d->addresses.size(); ++i)
                    fixture.index.emplace(d->addresses[i].path, i);
        }
        for (auto it = m_order.begin(); it != m_order.end();) {
            if (const auto *a = address(it->id, it->path)) {
                it->address = a;
                ++it;
            } else {
                m_levels.erase({it->id, it->path});
                it = m_order.erase(it);
            }
        }
    }

    void clearLevels()
    {
        m_levels.clear();
        m_order.clear();
    }

    const Address *address(Id id, const std::string &path) const
    {
        const auto it = m_fixtures.find(id);
        if (it == m_fixtures.end()) return nullptr;
        const auto &f = it->second;
        if (f.index.empty()) return f.device.address(path);
        const auto pos = f.index.find(path);
        return pos == f.index.end() ? nullptr : &f.device.addresses[pos->second];
    }

    bool send(Id id, const std::string &path, double value)
    {
        const auto *a = address(id, path);
        if (!a || !std::isfinite(value) || m_fixtures.at(id).device.patches.empty()) return false;
        auto [it, added] = m_levels.try_emplace({id, path});
        if (added) it->second = m_order.insert(m_order.end(), {id, path, value, a});
        else {
            it->second->value = value;
            // Even writing the same level takes priority on overlapping channels.
            m_order.splice(m_order.end(), m_order, it->second);
        }
        return true;
    }

    std::optional<double> value(Id id, const std::string &path) const
    {
        const auto it = m_levels.find({id, path});
        if (it == m_levels.end()) return std::nullopt;
        return it->second->value;
    }

    const Frames &render() const
    {
        for (auto &entry : m_frames) entry.second.fill(0);
        for (const auto &level : m_order) {
            const auto &d = m_fixtures.at(level.id).device;
            for (const auto &p : d.patches) {
                if (p.direction != Direction::Out) continue;
                auto it = m_frames.find({p.endpoint, p.universe});
                if (it != m_frames.end())
                    writeDmx(d, p, *level.address, level.value, it->second.data(), it->second.size());
            }
        }
        return m_frames;
    }

private:
    struct Fixture {
        Device device;
        std::unordered_map<std::string, std::size_t> index;
    };
    struct Level {
        Id id;
        std::string path;
        double value;
        const Address *address;
    };
    std::map<Id, Fixture> m_fixtures;
    std::list<Level> m_order;
    std::map<std::pair<Id, std::string>, std::list<Level>::iterator> m_levels;
    mutable Frames m_frames;
};

} // namespace pxs::core::device
