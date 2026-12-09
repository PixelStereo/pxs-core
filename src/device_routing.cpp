#include <pxs/core/device/routing.h>

namespace pxs::core::device {

Plan route(const Directory &directory, const Mute &mute, std::uint64_t device, Direction direction)
{
    Plan plan;
    const Device *d = directory.device(device);
    if (!d) {
        plan.refusal = Refusal::Gone;
        return plan;
    }
    if (mute.muted(d->kind)) {
        plan.refusal = Refusal::Muted;
        return plan;
    }
    bool silenced = false;
    for (const Patch &p : d->patches) {
        if (p.direction != direction) continue;
        const Endpoint *e = directory.endpoint(p.endpoint);
        if (!e || !allowed(d->kind, e->kind, direction)) continue;
        if (mute.muted(e->kind)) {
            silenced = true;
            continue;
        }
        plan.targets.push_back({p, *e});
    }
    if (plan.targets.empty()) plan.refusal = silenced ? Refusal::Muted : Refusal::SendsToNothing;
    return plan;
}

void SoundingNotes::sent(const std::string &port, const midi::Bytes &bytes)
{
    if (bytes.size() != 3 || (bytes[0] & 0xE0) != 0x80) return; // 0x8n, 0x9n
    const std::pair<std::uint8_t, std::uint8_t> note{static_cast<std::uint8_t>(bytes[0] & 0x0F), bytes[1]};
    if ((bytes[0] & 0x10) && bytes[2]) {
        m_notes[port].insert(note);
        return;
    }
    const auto it = m_notes.find(port);
    if (it == m_notes.end()) return;
    it->second.erase(note);
    if (it->second.empty()) m_notes.erase(it);
}

std::vector<SoundingNotes::Message> SoundingNotes::release(const std::string &port)
{
    std::vector<Message> out;
    const auto it = m_notes.find(port);
    if (it == m_notes.end()) return out;
    for (const auto &[channel, note] : it->second)
        out.push_back({port, midi::Bytes{static_cast<std::uint8_t>(0x80 | channel), note, 0}});
    m_notes.erase(it);
    return out;
}

std::vector<SoundingNotes::Message> SoundingNotes::releaseAll()
{
    std::vector<Message> out;
    for (const auto &[port, notes] : m_notes)
        for (const auto &[channel, note] : notes) out.push_back({port, midi::Bytes{static_cast<std::uint8_t>(0x80 | channel), note, 0}});
    m_notes.clear();
    return out;
}

void SoundingNotes::forget(const std::string &port) { m_notes.erase(port); }

} // namespace pxs::core::device
