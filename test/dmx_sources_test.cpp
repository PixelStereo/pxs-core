// The streams of DMX sources and the level a universe is made of: HTP and LTP, sACN priority, the packets that come late, a stream that
// ends, a source that is no longer live, the application's own
#include "check.h"

#include <pxs/core/dmx/sources.h>

#include <map>
#include <set>

using namespace pxs::core::dmx;

namespace {

Frame frame(bool sacn, int universe, std::uint8_t sequence, std::map<int, int> levels, Bytes cid = {}, int priority = 100)
{
    Frame f;
    f.sacn = sacn;
    f.universe = universe;
    f.sequence = sequence;
    f.cid = std::move(cid);
    f.priority = priority;
    f.values.assign(kChannelCount, 0);
    for (const auto &[channel, level] : levels) f.values[static_cast<std::size_t>(channel - 1)] = static_cast<std::uint8_t>(level);
    return f;
}

int at(const Bytes &b, int channel)
{
    return b.empty() ? -1 : b[static_cast<std::size_t>(channel - 1)];
}

const Bytes cidA(16, 'a'), cidB(16, 'b'), cidC(16, 'c');

void htpTakesTheHighestLevelOfEachChannel()
{
    Sources s;
    CHECK(s.ingest(frame(false, 0, 1, {{1, 100}, {2, 10}}), "10.0.0.1", 6454, 0).outcome == Sources::Outcome::Taken);
    CHECK(s.ingest(frame(false, 0, 1, {{1, 50}, {2, 200}}), "10.0.0.2", 6454, 0).outcome == Sources::Outcome::Taken);
    bool live = false;
    const Bytes htp = s.merged(false, 0, MergeMode::HTP, false, 10, &live);
    CHECK(live && at(htp, 1) == 100 && at(htp, 2) == 200);
    CHECK(s.streams().size() == 2);
    // a sender is its address and its port: the same address on another port is another stream
    CHECK(s.ingest(frame(false, 0, 1, {{3, 77}}), "10.0.0.1", 6455, 0).outcome == Sources::Outcome::Taken);
    CHECK(at(s.merged(false, 0, MergeMode::HTP, false, 10), 3) == 77 && s.streams().size() == 3);
    CHECK(s.merged(false, 1, MergeMode::HTP, false, 10).empty()); // another universe
}

void ltpTakesTheLastToChange()
{
    Sources s;
    s.ingest(frame(false, 0, 1, {{1, 200}}), "10.0.0.1", 6454, 0);
    s.ingest(frame(false, 0, 1, {{1, 10}}), "10.0.0.2", 6454, 0); // b changes channel 1 after a did
    CHECK(at(s.merged(false, 0, MergeMode::LTP, false, 10), 1) == 10);
    s.ingest(frame(false, 0, 2, {{1, 90}}), "10.0.0.1", 6454, 1); // a changes it again
    CHECK(at(s.merged(false, 0, MergeMode::LTP, false, 10), 1) == 90);
    // a frame that changes nothing is not a change: b stays the last to have changed channel 2? neither did, so a (the later one to arrive) wins
    s.ingest(frame(false, 0, 3, {{1, 90}}), "10.0.0.2", 6454, 2);
    CHECK(at(s.merged(false, 0, MergeMode::LTP, false, 10), 1) == 90);
}

void sacnPriorityFirst()
{
    Sources s;
    s.ingest(frame(true, 5, 1, {{1, 255}}, cidA, 100), "10.0.0.1", 5568, 0);
    s.ingest(frame(true, 5, 1, {{1, 20}}, cidB, 150), "10.0.0.2", 5568, 0);
    CHECK(at(s.merged(true, 5, MergeMode::HTP, false, 10), 1) == 20);       // only the highest priority's sources count
    s.ingest(frame(true, 5, 1, {{1, 60}}, cidC, 150), "10.0.0.1", 5568, 0); // another source at that priority: HTP between them
    CHECK(at(s.merged(true, 5, MergeMode::HTP, false, 10), 1) == 60);
    CHECK(s.merged(false, 5, MergeMode::HTP, false, 10).empty()); // Art-Net universe 5 is another thing
    // a lower priority that is met after the higher one does not count either (the streams are met in the order of their keys)
    Sources t;
    t.ingest(frame(true, 7, 1, {{1, 30}}, cidA, 150), "10.0.0.1", 5568, 0);
    t.ingest(frame(true, 7, 1, {{1, 250}}, cidC, 100), "10.0.0.2", 5568, 0);
    CHECK(at(t.merged(true, 7, MergeMode::HTP, false, 1), 1) == 30);
}

void aPacketThatComesLateIsNotTaken()
{
    Sources s;
    CHECK(s.ingest(frame(true, 1, 10, {{1, 5}}, cidA), "10.0.0.1", 5568, 0).outcome == Sources::Outcome::Taken);
    CHECK(s.ingest(frame(true, 1, 9, {{1, 6}}, cidA), "10.0.0.1", 5568, 1).outcome == Sources::Outcome::Reordered);
    CHECK(s.reordered() == 1 && at(s.merged(true, 1, MergeMode::HTP, false, 2), 1) == 5);
    CHECK(s.ingest(frame(true, 1, 11, {{1, 7}}, cidA), "10.0.0.1", 5568, 2).outcome == Sources::Outcome::Taken);
    CHECK(at(s.merged(true, 1, MergeMode::HTP, false, 3), 1) == 7);
    // a jump back of 20 or more is a source that restarted
    CHECK(s.ingest(frame(true, 1, 200, {{1, 8}}, cidA), "10.0.0.1", 5568, 3).outcome == Sources::Outcome::Taken);
    CHECK(s.ingest(frame(true, 1, 100, {{1, 9}}, cidA), "10.0.0.1", 5568, 4).outcome == Sources::Outcome::Taken);
    // The number wraps: 0 follows 255, and 254 is late then
    Sources w;
    CHECK(w.ingest(frame(true, 1, 255, {{1, 1}}, cidA), "10.0.0.1", 5568, 0).outcome == Sources::Outcome::Taken);
    CHECK(w.ingest(frame(true, 1, 0, {{1, 2}}, cidA), "10.0.0.1", 5568, 1).outcome == Sources::Outcome::Taken);
    CHECK(w.ingest(frame(true, 1, 254, {{1, 3}}, cidA), "10.0.0.1", 5568, 2).outcome == Sources::Outcome::Reordered);
    // Art-Net: sequence 0 is "not used"
    Sources a;
    CHECK(a.ingest(frame(false, 0, 5, {{1, 1}}), "h", 6454, 0).outcome == Sources::Outcome::Taken);
    CHECK(a.ingest(frame(false, 0, 4, {{1, 2}}), "h", 6454, 1).outcome == Sources::Outcome::Reordered);
    CHECK(a.ingest(frame(false, 0, 0, {{1, 3}}), "h", 6454, 2).outcome == Sources::Outcome::Taken);
}

void aStreamThatEndsIsForgotten()
{
    Sources s;
    s.ingest(frame(true, 1, 1, {{1, 5}}, cidA), "10.0.0.1", 5568, 0);
    Frame end = frame(true, 1, 2, {}, cidA);
    end.terminated = true;
    CHECK(s.ingest(end, "10.0.0.1", 5568, 1).outcome == Sources::Outcome::Terminated);
    CHECK(s.streams().empty() && s.merged(true, 1, MergeMode::HTP, false, 2).empty());
}

void aSourceThatIsNotHeardIsNotLiveThenForgotten()
{
    Sources s;
    s.ingest(frame(false, 0, 1, {{1, 9}}), "10.0.0.1", 6454, 0);
    CHECK(!s.merged(false, 0, MergeMode::HTP, false, Sources::kStaleMs - 1).empty());
    bool live = true;
    CHECK(s.merged(false, 0, MergeMode::HTP, false, Sources::kStaleMs + 1, &live).empty() && !live && s.streams().size() == 1);
    s.prune(Sources::kForgetMs - 1);
    CHECK(s.streams().size() == 1);
    s.prune(Sources::kForgetMs + 1);
    CHECK(s.streams().empty());
    // and a stream that came back after being stale takes any sequence number
    s.ingest(frame(true, 1, 50, {{1, 1}}, cidA), "h", 5568, 0);
    CHECK(s.ingest(frame(true, 1, 10, {{1, 2}}, cidA), "h", 5568, Sources::kStaleMs + 1).outcome == Sources::Outcome::Taken);
}

Frame synced(int universe, std::uint8_t sequence, int level, int sync, Bytes cid = cidA, bool force = false)
{
    Frame f = frame(true, universe, sequence, {{1, level}}, std::move(cid));
    f.sync = sync;
    f.forceSync = force;
    return f;
}

void synchronizedUniversesChangeTogether()
{
    using Outcome = Sources::Outcome;
    using Universes = std::set<int>;
    Sources s;
    const auto level = [&s](int universe, std::int64_t now) { return at(s.merged(true, universe, MergeMode::HTP, false, now), 1); };
    const auto in = [&s](const Frame &f, std::int64_t now) { return s.ingest(f, "h", 5568, now).outcome; };

    // Until the first Sync packet, nothing waits
    CHECK(s.synchronize({100, 1, cidA}, 0).empty()); // nobody named that universe yet: it is another receiver's
    CHECK(in(synced(1, 1, 10, 100), 0) == Outcome::Taken && in(synced(2, 1, 10, 100), 0) == Outcome::Taken);
    CHECK((s.syncUniverses() == Universes{100}));
    CHECK(s.synchronize({100, 1, cidA}, 1).empty());

    CHECK(in(synced(1, 2, 20, 100), 2) == Outcome::Held && in(synced(2, 2, 20, 100), 3) == Outcome::Held);
    CHECK(in(synced(3, 1, 30, 100), 3) == Outcome::Held); // a universe whose first levels wait is not there yet
    CHECK(level(1, 4) == 10 && level(2, 4) == 10 && level(3, 4) == -1);
    CHECK(in(synced(1, 3, 21, 100), 4) == Outcome::Held && in(synced(1, 2, 99, 100), 5) == Outcome::Reordered);
    CHECK(in(synced(4, 1, 40, 101), 5) == Outcome::Taken && in(synced(5, 1, 50, 0), 5) == Outcome::Taken); // another one's, and nobody's
    CHECK(s.synchronize({101, 1, cidA}, 5).empty());
    CHECK((s.synchronize({100, 2, cidA}, 6) == Universes{1, 2, 3}));
    CHECK(level(1, 6) == 21 && level(2, 6) == 20 && level(3, 6) == 30);
    CHECK(in(synced(1, 4, 22, 100), 7) == Outcome::Held);
    CHECK(s.synchronize({100, 1, cidA}, 8).empty() && level(1, 8) == 21); // a Sync packet that comes late
    CHECK((s.synchronize({100, 1, cidB}, 8) == Universes{1}));            // from another sender, it is not late

    // The Sync packets stop: the levels stay as they are, as long as the source is heard...
    const auto lost = Sources::kStaleMs + 8;
    CHECK(in(synced(1, 5, 23, 100), 2000) == Outcome::Held && in(synced(1, 6, 24, 100), lost) == Outcome::Held && level(1, lost + 1) == 22);
    CHECK((s.synchronize({100, 1, cidB}, lost + 1) == Universes{1}) && level(1, lost + 1) == 24); // ...until they come back
    // ...or are taken again without them, if the source says so
    CHECK(in(synced(1, 7, 25, 100, cidA, true), lost + 2) == Outcome::Held);
    CHECK(in(synced(1, 8, 26, 100, cidA, true), 2 * lost) == Outcome::Taken && level(1, 2 * lost) == 26);

    // No longer synchronized: at once, and what waited is dropped
    s.synchronize({100, 2, cidB}, 2 * lost + 1);
    CHECK(in(synced(1, 9, 27, 100), 2 * lost + 2) == Outcome::Held && in(synced(1, 10, 28, 0), 2 * lost + 3) == Outcome::Taken);
    CHECK(s.synchronize({100, 3, cidB}, 2 * lost + 4).empty() && level(1, 2 * lost + 4) == 28);
}

void whatWaitsDoesNotOutliveItsSource()
{
    Sources s;
    s.ingest(synced(1, 1, 10, 100), "h", 5568, 0);
    s.synchronize({100, 1, cidA}, 0);
    s.ingest(synced(1, 2, 20, 100), "h", 5568, 1);
    Frame end = synced(1, 3, 0, 100);
    end.terminated = true;
    s.ingest(end, "h", 5568, 2);
    CHECK(s.synchronize({100, 2, cidA}, 3).empty() && s.streams().empty() && s.syncUniverses().empty());

    s.ingest(synced(1, 1, 10, 100), "h", 5568, 4); // the synchronization of a source that comes back goes on
    CHECK(s.streams().empty() && s.synchronize({100, 3, cidA}, 5).size() == 1);
    s.ingest(synced(1, 2, 20, 100), "h", 5568, 6);
    CHECK(s.synchronize({100, 4, cidA}, 6 + Sources::kStaleMs).empty()); // levels of long ago
    s.ingest(synced(1, 3, 20, 100), "h", 5568, 7);
    s.prune(8 + Sources::kForgetMs);
    CHECK(s.syncUniverses().empty());
    CHECK(s.ingest(synced(1, 1, 10, 100), "h", 5568, 9 + Sources::kForgetMs).outcome == Sources::Outcome::Taken); // all is forgotten
}

void theApplicationsOwnIsLeftOutWhenAsked()
{
    Sources s;
    const auto own = [](const Frame &f) { return f.cid == cidA; };
    const auto r = s.ingest(frame(true, 2, 1, {{1, 80}}, cidA), "10.0.0.1", 5568, 0, own, "output");
    CHECK(r.stream && r.stream->own && r.stream->frame.name == "output");
    s.ingest(frame(true, 2, 1, {{1, 30}}, cidB), "10.0.0.2", 5568, 0, own, "output");
    CHECK(at(s.merged(true, 2, MergeMode::HTP, false, 1), 1) == 80);
    CHECK(at(s.merged(true, 2, MergeMode::HTP, true, 1), 1) == 30);
    // once known as its own, a stream stays so
    const auto never = [](const Frame &) { return false; };
    CHECK(s.ingest(frame(true, 2, 2, {{1, 81}}, cidA), "10.0.0.1", 5568, 1, never, "output").stream->own);
}

void whatChangedIsToldForALogLine()
{
    Sources s;
    auto first = s.ingest(frame(false, 0, 1, {{1, 5}}), "10.0.0.1", 6454, 0);
    CHECK(first.changed == kChannelCount && first.firstChanged.size() == 8 && first.firstChanged.front() == 0); // all of a first frame
    auto same = s.ingest(frame(false, 0, 2, {{1, 5}}), "10.0.0.1", 6454, 1);
    CHECK(same.changed == 0 && same.firstChanged.empty());
    auto two = s.ingest(frame(false, 0, 3, {{3, 9}, {7, 1}}), "10.0.0.1", 6454, 2);
    CHECK(two.changed == 3 && two.firstChanged == std::vector<int>({0, 2, 6}) && two.stream->ip == "10.0.0.1:6454");
}

void aCrowdIsLimited()
{
    Sources s;
    for (std::size_t i = 0; i < Sources::kMaxStreams; ++i)
        CHECK(s.ingest(frame(false, 0, 1, {}), "h" + std::to_string(i), 6454, 0).outcome == Sources::Outcome::Taken);
    CHECK(s.ingest(frame(false, 0, 1, {}), "one-more", 6454, 0).outcome == Sources::Outcome::Full);
    CHECK(s.ingest(frame(false, 0, 2, {{1, 1}}), "h0", 6454, 1).outcome == Sources::Outcome::Taken); // a known stream still is
}

} // namespace

int main()
{
    htpTakesTheHighestLevelOfEachChannel();
    ltpTakesTheLastToChange();
    sacnPriorityFirst();
    aPacketThatComesLateIsNotTaken();
    aStreamThatEndsIsForgotten();
    aSourceThatIsNotHeardIsNotLiveThenForgotten();
    synchronizedUniversesChangeTogether();
    whatWaitsDoesNotOutliveItsSource();
    theApplicationsOwnIsLeftOutWhenAsked();
    whatChangedIsToldForALogLine();
    aCrowdIsLimited();
    return pxs_test::finish("dmx_sources");
}
