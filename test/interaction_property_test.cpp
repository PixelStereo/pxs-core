// Random interactions, run against a host that checks what the runner does to it. Properties, not recorded outputs (those depend on the
// platform's floating point): whatever the interactions and the events, a step never writes a value that is not finite nor outside what the
// target declares, never throws, a document written is read back to the same document, and a run is the same run when it is run again.
// PXS_PROPERTY_SEEDS sets how many random setups are tried (more under the sanitizers).
#include <pxs/core/interaction/runner.h>

#include "check.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>

using namespace pxs::core;
using namespace pxs::core::interaction;
namespace flt = pxs::core::filter;

namespace {

const char *const kPaths[] = {"f1", "f2", "i1", "b1", "ch1", "trig1", "trig2", "txt", "pt/x", "pt/y", "col/r", "col/g", "col/b", "col/a",
                              "ro", "output/dmx/1", "output/osc/x", "control/k"};

// What the runner asked of the host, folded into one number: the same run gives the same number
struct Log {
    std::uint64_t hash = 14695981039346656037ull;
    void add(double v)
    {
        std::uint64_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        hash = (hash ^ bits) * 1099511628211ull;
    }
    void add(const std::string &s)
    {
        for (const char c : s) hash = (hash ^ std::uint64_t(static_cast<unsigned char>(c))) * 1099511628211ull;
    }
};

struct Mock : Host {
    std::map<std::pair<std::uint64_t, std::string>, double> val;
    unsigned frame = 0;
    mutable Log log;
    static bool known(const std::string &p)
    {
        for (const char *k : kPaths)
            if (p == k) return true;
        return false;
    }
    static Info declared(const std::string &p)
    {
        Info i;
        if (p == "f1" || p == "f2") {
            i.type = Info::Type::Float;
            i.step = 0.01;
        } else if (p == "i1") {
            i.type = Info::Type::Int;
            i.min = 0;
            i.max = 10;
            i.step = 1;
        } else if (p == "b1") i.type = Info::Type::Bool;
        else if (p == "ch1") {
            i.type = Info::Type::Choice;
            i.choices = {"a", "b", "c"};
        } else if (p == "trig1" || p == "trig2") i.type = Info::Type::Trigger;
        else if (p == "txt") i.type = Info::Type::Text;
        else if (p == "pt/x") i.pointComponent = 0;
        else if (p == "pt/y") i.pointComponent = 1;
        else if (p == "ro") i.access = Info::Read;
        else if (p.rfind("col/", 0) == 0) i.colorComponent = 0;
        return i;
    }
    bool info(std::uint64_t h, const std::string &p, Info *o) const override
    {
        if (!known(p) || h > 3) return false;
        *o = declared(p);
        return true;
    }
    bool read(std::uint64_t h, const std::string &p, double *v) const override
    {
        const auto it = val.find({h, p});
        if (it == val.end()) return false;
        *v = it->second;
        return true;
    }
    bool write(std::uint64_t h, const std::string &p, const Value &v) override
    {
        if (!known(p)) return false;
        const Info info = declared(p);
        double d = 0;
        if (const auto *x = v.get<double>()) {
            d = *x;
            CHECK(std::isfinite(d));
            // A point's components are written in raw XY units: the host holds them within its range (the tree does); the others are held here
            if (info.isNumber() && info.pointComponent < 0) CHECK(d >= info.min && d <= info.max);
        } else if (const auto *b = v.get<bool>()) d = *b;
        else if (v.get<std::string>()) d = -5;
        log.add(double(h));
        log.add(p);
        log.add(d);
        if (!v.get<std::string>() && v.kind() != Value::Kind::Nothing) val[{h, p}] = d;
        return true;
    }
    bool writable(std::uint64_t h) const override { return h != 2; }
    bool writeOutput(const std::string &p, double v, bool) override
    {
        const bool mine = p.rfind("output/", 0) == 0;
        if (mine) {
            CHECK(std::isfinite(v));
            log.add(p);
            log.add(v);
        }
        return mine;
    }
    bool rewritesEachFrame(const std::string &p) const override { return p.rfind("output/dmx", 0) == 0; }
    void sendOsc(const Consequence &c, double v) override
    {
        CHECK(std::isfinite(v));
        log.add(c.oscAddress);
        log.add(v);
    }
    double audioBand(bool in, double lo, double hi) override { return std::fmod(std::sin(frame * 0.3 + lo * 1e-3 + hi * 1e-4 + in), 1.0) * 0.5 + 0.5; }
    double audioLevel(bool in) override { return std::fabs(std::sin(frame * 0.17 + in)); }
    double audioOnset(bool in) override { return frame % 7 == 0 ? 1.0 : 0.1 * in; }
    bool adsr(const std::string &k, std::array<double, 4> *o) const override
    {
        if (k != "adsr1") return false;
        *o = {0.01 + (frame % 5) * 0.01, 0.2, 0.4, 0.3};
        return true;
    }
    void fired(std::uint64_t id, bool met) override
    {
        log.add(double(id));
        log.add(double(met));
    }
};

// One random setup run for `frames` frames: what the host saw, as a number
std::uint64_t play(int seed, int frames, std::string *document)
{
    std::mt19937_64 r(std::uint64_t(seed) * 7919 + 1);
    auto u = [&](double lo, double hi) { return lo + (hi - lo) * std::uniform_real_distribution<double>(0, 1)(r); };
    auto pick = [&](int n) { return int(r() % std::uint64_t(n)); };
    Mock host;
    for (auto *p : kPaths) for (std::uint64_t h = 0; h < 3; ++h) host.val[{h, p}] = u(0, 1);
    Runner runner(host);
    auto stages = [&](int maxn) {
        std::vector<Stage> v;
        for (int i = 0, n = pick(maxn + 1); i < n; ++i) {
            Stage s = Stage::made(flt::Kind(pick(flt::kKindCount)));
            s.enabled = pick(6) != 0;
            s.op = flt::MathOp(pick(flt::kMathOpCount));
            if (s.kind == flt::Kind::Envelope && pick(2)) s.adsrControl = pick(5) ? "adsr1" : "nope";
            if (s.kind == flt::Kind::Toggle || pick(5) == 0) {}
            v.push_back(s);
        }
        return v;
    };
    auto source = [&](Interaction &it) {
        it.source = Source(pick(5));
        it.key = pick(2) ? "k" : "j";
        it.midiChannel = pick(3);
        it.midiNumber = pick(3);
        it.midiMessage = MidiKind(pick(2));
        it.oscAddress = pick(2) ? "/a" : "/b";
        it.oscArgument = pick(2);
        it.sourceHolder = pick(3) == 0 ? 1 : 0;
        static const char *src[] = {"f1", "f2", "i1", "b1", "ch1", "ro", "col", "control/k", "missing"};
        it.sourcePath = src[pick(9)];
        if (it.source == Source::Audio) { it.audioFeature = AudioFeature(pick(4)); it.audioInput = pick(2); it.audioLow = 20; it.audioHigh = u(100, 8000); }
    };
    std::vector<Interaction> list;
    for (int n = 1 + pick(7), id = 1; n > 0; --n, ++id) {
        Interaction it;
        it.id = std::uint64_t(id);
        it.enabled = pick(10) != 0;
        source(it);
        it.master = pick(4) ? 1.0 : u(0, 1);
        it.takeover = Takeover(pick(2));
        it.sharedFilters = stages(2);
        it.filters = stages(4);
        if (pick(4) == 0) {
            it.mode = Mode::Action;
            for (int c = 0, k = pick(3); c < k; ++c) { Condition cd; cd.op = ConditionOp(pick(kConditionOpCount)); cd.a = u(0, 1); cd.b = cd.a + u(0, 0.5); it.conditions.push_back(cd); }
            it.conditionsAll = pick(2);
            auto cons = [&](std::vector<Consequence> &v) {
                for (int c = 0, k = pick(3); c < k; ++c) {
                    Consequence q;
                    static const char *t[] = {"f1", "b1", "trig1", "ch1", "output/osc/x", "i1"};
                    q.holder = pick(4) == 0 ? 1 : 0; q.path = t[pick(6)]; q.value = u(0, 1);
                    if (pick(4) == 0) { q.oscDestination = "h:1"; q.oscAddress = "/o"; }
                    v.push_back(q);
                }
            };
            cons(it.onTrue); cons(it.onFalse);
        } else {
            static const char *tg[] = {"f1", "f2", "i1", "b1", "ch1", "trig1", "trig2", "txt", "pt", "col", "ro", "output/dmx/1", "output/osc/x", "nowhere", ""};
            it.path = tg[pick(15)];
            it.holder = pick(5) == 0 ? (pick(2) ? 2 : 1) : 0;
            it.colorMapAlpha = pick(2);
            if (it.path == "col" && pick(3)) { it.source = Source::Osc; it.oscAddress = "/a"; it.oscArgument = 0; }
            if (it.path == "col") for (auto &st : it.filters) if (pick(2)) st.enabled = false;
            if (it.path == "pt") { Interaction y; y.id = 0; source(y); y.filters = stages(2); it.xyInputs.push_back(y); }
        }
        list.push_back(it);
    }
        runner.setInteractions(list);
    const auto mine = runner.interactions();
    for (int f = 0; f < frames; ++f) {
        host.frame = unsigned(f);
        for (int k = 0; k < 4; ++k) if (pick(2)) { auto &kv = *std::next(host.val.begin(), pick(int(host.val.size()))); kv.second = pick(6) ? u(0, 1) : std::floor(u(0, 3)); }
        for (int e = 0, n = pick(4) == 0 ? pick(5) : (pick(2) ? 1 : 0); e < n; ++e) {
            const Interaction &it = mine[std::size_t(pick(int(mine.size())))];
            Event ev;
            ev.source = it.source; ev.address = it.source == Source::Osc ? it.oscAddress : it.source == Source::Keyboard ? it.key : it.sourcePath;
            ev.channel = it.midiChannel; ev.message = it.midiMessage; ev.number = it.midiNumber; ev.argument = it.oscArgument;
            ev.holder = it.sourceHolder;
            ev.value = pick(5) == 0 ? double(pick(2)) : u(0, 1);
            if (pick(10) == 0) ev.value = std::nan("");
            if (it.source == Source::Osc && pick(2) == 0) { ev.colorComponents = pick(2) ? 3 : 4; for (auto &c : ev.color) c = u(0, 1); }
            if (it.source == Source::Internal && pick(2)) { ev.address = "control/k"; }
            runner.feed(ev);
        }
        if (pick(60) == 0) runner.feedControlAction("control/k", u(0, 1));
        const double dt = pick(20) == 0 ? 0.0 : pick(2) ? 1 / 60.0 : u(0, 0.3);
            runner.step(dt);
            std::vector<Telemetry> t;
            runner.sampleLevels(&t);
        }
    if (document) *document = runner.toJson();
    return host.log.hash;
}

void properties()
{
    const char *env = std::getenv("PXS_PROPERTY_SEEDS");
    const int seeds = env ? std::max(1, std::atoi(env)) : 80;
    for (int seed = 0; seed < seeds; ++seed) {
        std::string document;
        const std::uint64_t first = play(seed, 120, &document);
        CHECK_EQ(play(seed, 120, nullptr), first); // the same setup is the same run
        Mock host;
        Runner again(host);
        std::string why;
        CHECK(again.load(document, &why)); // a document the runner wrote, it reads
        CHECK_EQ(again.toJson(), document); // and writes back the same
    }
}

} // namespace

int main()
{
    properties();
    return pxs_test::finish("interaction_property");
}
