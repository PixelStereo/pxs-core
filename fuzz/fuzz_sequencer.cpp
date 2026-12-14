#include <pxs/core/sequence/sequencer.h>

#include <cstdlib>

// Bytes drive the sequencer: they build and edit sequences, play them, stop them and move time, with a host that calls back into it from
// its recalls (a GO, a STOP, an edit, a removal). Nothing may crash, and what the sequencer says of itself stays within its lists.
namespace {

using namespace pxs::core::sequence;

struct Reader {
    const std::uint8_t *p;
    std::size_t n;
    int next() { return n ? (n--, *p++) : 0; }
    bool more() const { return n > 0; }
};

class FuzzHost : public Host
{
public:
    Sequencer *seq = nullptr;
    Reader *in = nullptr;
    BeatClock clock;
    int depth = 0;

    bool hasSnapshot(std::uint64_t id) const override { return id % 3 != 0; }
    bool recallSnapshot(std::uint64_t id, const StepFade &) override
    {
        if (!hasSnapshot(id)) return false;
        callBack();
        return true;
    }
    double snapshotDuration(std::uint64_t id, const StepFade &) const override { return double(id % 4) * 0.5; }
    bool hasPreset(std::uint64_t id) const override { return id % 2 == 0; }
    bool recallPreset(std::uint64_t id, const StepFade &, const pxs::core::tree::Preset &) override
    {
        if (!hasPreset(id)) return false;
        callBack();
        return true;
    }
    void controlTimeline(std::uint64_t, pxs::core::timeline::Action, double, pxs::core::timeline::Loop, int) override {}
    double timelinePlayTime(std::uint64_t id) const override { return id % 5 == 0 ? 1e300 : double(id % 5); }
    double timelineRemaining(std::uint64_t id) const override { return id % 7 == 0 ? 0 : double(id % 3); }
    const BeatClock &beatClock() const override { return clock; }

    void callBack()
    {
        if (!seq || !in || !in->more() || depth > 3) return;
        ++depth;
        switch (in->next() % 8) {
        case 0: seq->go(); break;
        case 1: seq->stopAll(); break;
        case 2: seq->stop(); break;
        case 3: seq->remove(in->next() % 4); break;
        case 4: seq->goTo(in->next() % 5); break;
        case 5: seq->advance(double(in->next()) * 0.1); break;
        case 6: seq->back(); break;
        default: break;
        }
        --depth;
    }
};

Step makeStep(Reader &in, std::uint64_t sequences, bool allowGroup)
{
    Step st;
    const int kind = in.next() % (allowGroup ? 5 : 4);
    const std::uint64_t id = std::uint64_t(in.next() % 12);
    switch (kind) {
    case 0: st.snapshot = id; break;
    case 1: st.preset = id; break;
    case 2: st.timeline = id; st.action = pxs::core::timeline::Action(in.next() % 7); break;
    case 3: st.sequence = sequences ? 1 + id % sequences : id; break;
    default:
        for (int i = 0, n = in.next() % 4; i < n; ++i) st.actions.push_back(makeStep(in, sequences, false));
        break;
    }
    st.preWait = double(in.next() % 4) * 0.5;
    st.postWait = double(in.next() % 4) * 0.5;
    st.next = in.next() % 2 ? Continue::AutoFollow : Continue::Wait;
    st.quantize = double(in.next() % 3);
    return st;
}

Sequence makeSequence(Reader &in, std::uint64_t sequences)
{
    Sequence s;
    s.loop = in.next() % 4 == 0;
    s.beats = in.next() % 4 == 0;
    s.tracking = in.next() % 4 != 0;
    s.editMode = in.next() % 8 == 0;
    for (int i = 0, n = in.next() % 6; i < n; ++i) s.steps.push_back(makeStep(in, sequences, true));
    return s;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    FuzzHost host;
    Sequencer seq(host);
    Reader in{data, size};
    host.seq = &seq;
    host.in = &in;
    for (int ops = 0; in.more() && ops < 400; ++ops) {
        switch (in.next() % 16) {
        case 0: seq.add(makeSequence(in, std::uint64_t(seq.count() + 1))); break;
        case 1: seq.remove(in.next() % 5); break;
        case 2: seq.setSequence(in.next() % 5, makeSequence(in, std::uint64_t(seq.count()))); break;
        case 3: seq.go(); break;
        case 4: seq.back(); break;
        case 5: seq.goTo(in.next() % 8, in.next() % 2); break;
        case 6: seq.stop(); break;
        case 7: seq.stopAll(); break;
        case 8: seq.advance(double(in.next()) * 0.05); break;
        case 9: seq.setCurrent(in.next() % 6 - 1); break;
        case 10: seq.goWithoutTiming(); break;
        case 11: seq.loadAsNext(in.next() % 5, in.next() % 8); break;
        case 12: seq.goToStepOf(in.next() % 5, in.next() % 8); break;
        case 13: seq.cueById(seq.sequenceId(in.next() % 5), std::uint64_t(in.next())); break;
        case 14: {
            const std::string text = seq.toJson();
            if (!seq.fromJson(text, in.next() % 4)) std::abort(); // what it writes it reads
            if (seq.toJson() != text) std::abort();
            break;
        }
        default: seq.setStartupSequence(in.next() % 5 - 1), seq.setStartupStep(in.next() % 8), seq.playStartup(); break;
        }
        // What it says of itself stays within its lists
        const int n = seq.count();
        if (seq.current() < -1 || seq.current() >= n) std::abort();
        for (int i = 0; i < n; ++i) {
            if (seq.positionOf(i) < -1 || seq.positionOf(i) >= int(seq.sequence(i).steps.size())) std::abort();
            if (seq.indexOfSequence(seq.sequenceId(i)) != i) std::abort();
        }
        if (seq.next() >= int(seq.current() >= 0 ? seq.sequence(seq.current()).steps.size() : 0)) std::abort();
        for (const auto &run : seq.runs())
            if (run.step < -1) std::abort();
    }
    return 0;
}
