#include "internal.h"

namespace {
namespace interaction = pxs::core::interaction;

// The host the application gave, as the runner asks it
class CInteractionHost final : public interaction::Host
{
public:
    pxs_interaction_host h{};

    bool info(std::uint64_t holder, const std::string &path, interaction::Info *out) const override
    {
        pxs_interaction_info c{};
        c.color_component = -1;
        c.point_component = -1;
        if (h.info(h.user, holder, path.c_str(), &c) != 1) return false;
        if (c.type < PXS_PARAM_FLOAT || c.type > PXS_PARAM_TRIGGER) return false;
        interaction::Info declared;
        declared.type = interaction::Info::Type(c.type);
        declared.access = c.access & interaction::Info::ReadWrite;
        declared.min = c.min;
        declared.max = c.max;
        declared.step = c.step;
        if (c.choices)
            for (std::size_t i = 0; i < std::min<std::size_t>(c.choice_count, 4096); ++i) declared.choices.emplace_back(c.choices[i] ? c.choices[i] : "");
        declared.colorComponent = c.color_component;
        declared.pointComponent = c.point_component;
        *out = std::move(declared);
        return true;
    }
    bool read(std::uint64_t holder, const std::string &path, double *value) const override
    {
        return h.read(h.user, holder, path.c_str(), value) == 1;
    }
    bool write(std::uint64_t holder, const std::string &path, const core::Value &value) override
    {
        pxs_value v;
        toC(value, v);
        return h.write(h.user, holder, path.c_str(), &v) == 1;
    }
    bool writable(std::uint64_t holder) const override { return !h.writable || h.writable(h.user, holder) != 0; }
    void written(std::uint64_t holder, const std::string &path) override
    {
        if (h.written) h.written(h.user, holder, path.c_str());
    }
    bool writeOutput(const std::string &path, double value, bool action) override
    {
        return h.write_output && h.write_output(h.user, path.c_str(), value, action ? 1 : 0) == 1;
    }
    bool rewritesEachFrame(const std::string &path) const override
    {
        return h.rewrites_each_frame && h.rewrites_each_frame(h.user, path.c_str()) == 1;
    }
    void runConsequence(const interaction::Consequence &c, double sourceValue) override
    {
        if (!c.sendsOsc() && h.run_consequence &&
            h.run_consequence(h.user, c.holder, c.path.c_str(), c.value, c.time, c.curve, sourceValue) == 1)
            return;
        Host::runConsequence(c, sourceValue);
    }
    void sendOsc(const interaction::Consequence &c, double sourceValue) override
    {
        if (h.send_osc)
            h.send_osc(h.user, c.oscDestination.c_str(), c.oscAddress.c_str(), c.oscArguments.empty() ? "[]" : c.oscArguments.c_str(),
                       sourceValue);
    }
    double audioBand(bool input, double low, double high) override { return h.audio_band ? h.audio_band(h.user, input ? 1 : 0, low, high) : 0; }
    double audioLevel(bool input) override { return h.audio_level ? h.audio_level(h.user, input ? 1 : 0) : 0; }
    double audioOnset(bool input) override { return h.audio_onset ? h.audio_onset(h.user, input ? 1 : 0) : 0; }
    bool adsr(const std::string &key, std::array<double, 4> *out) const override
    {
        return h.adsr && h.adsr(h.user, key.c_str(), out->data()) == 1;
    }
    void fired(std::uint64_t interaction, bool met) override
    {
        if (h.fired) h.fired(h.user, interaction, met ? 1 : 0);
    }
};

void giveError(char **error, const std::string &why)
{
    if (error) *error = duplicate(why);
}
} // namespace

extern "C" {

// ---- interactions ----

struct pxs_interactions {
    CInteractionHost host;
    interaction::Runner runner{host};
    capi::Lifetime life;
};

pxs_interactions *pxs_interactions_new(const pxs_interaction_host *host)
{
    if (!host || host->size < offsetof(pxs_interaction_host, write) + sizeof host->write) return nullptr;
    PXS_TRY(nullptr, {
        auto *r = new pxs_interactions();
        std::memcpy(&r->host.h, host, std::min(host->size, sizeof(pxs_interaction_host)));
        r->host.h.size = sizeof(pxs_interaction_host);
        if (!r->host.h.info || !r->host.h.read || !r->host.h.write) {
            delete r;
            return nullptr;
        }
        return r;
    })
}

void pxs_interactions_free(pxs_interactions *runner) { capi::release(runner); }

int pxs_interactions_load(pxs_interactions *runner, const char *json, char **error)
{
    const capi::Call call(runner);
    if (error) *error = nullptr;
    if (!runner || !json) return PXS_ERR_ARGUMENT;
    if (runner->runner.busy()) return PXS_ERR_REFUSED;
    PXS_TRY(PXS_ERR_INTERNAL, {
        std::string why;
        if (runner->runner.load(json, &why)) return PXS_OK;
        giveError(error, why);
        return PXS_ERR_MALFORMED;
    })
}

char *pxs_interactions_save(const pxs_interactions *runner)
{
    const capi::Call call(runner);
    if (!runner) return nullptr;
    PXS_TRY(nullptr, return duplicate(runner->runner.toJson());)
}

int pxs_interactions_set(pxs_interactions *runner, const char *interaction_json, uint64_t *id)
{
    const capi::Call call(runner);
    if (!runner || !interaction_json) return PXS_ERR_ARGUMENT;
    if (runner->runner.busy()) return PXS_ERR_REFUSED;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const auto it = interaction::interactionFromJson(interaction_json);
        if (!it) return PXS_ERR_MALFORMED;
        std::uint64_t given = it->id;
        if (!given || !runner->runner.setInteraction(*it)) given = runner->runner.addInteraction(*it);
        if (id) *id = given;
        return PXS_OK;
    })
}

int pxs_interactions_remove(pxs_interactions *runner, uint64_t id)
{
    const capi::Call call(runner);
    if (!runner) return PXS_ERR_ARGUMENT;
    if (runner->runner.busy()) return PXS_ERR_REFUSED;
    PXS_TRY(PXS_ERR_INTERNAL, return runner->runner.removeInteraction(id) ? PXS_OK : PXS_ERR_NOT_FOUND;)
}

int pxs_interactions_set_graph(pxs_interactions *runner, const char *graph_json, char **error)
{
    const capi::Call call(runner);
    if (error) *error = nullptr;
    if (!runner || !graph_json) return PXS_ERR_ARGUMENT;
    if (runner->runner.busy()) return PXS_ERR_REFUSED;
    PXS_TRY(PXS_ERR_INTERNAL, {
        std::string why;
        const auto graph = interaction::graphFromJson(graph_json, &why);
        if (graph && runner->runner.setGraph(*graph, &why)) return PXS_OK;
        giveError(error, why);
        return PXS_ERR_MALFORMED;
    })
}

int pxs_interactions_feed(pxs_interactions *runner, const pxs_interaction_event *event)
{
    const capi::Call call(runner);
    if (!runner || !event || event->source < 0 || event->source >= interaction::kSourceCount || event->message < 0 || event->message > 3)
        return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        interaction::Event e;
        e.source = interaction::Source(event->source);
        if (event->address) e.address = event->address;
        if (event->port) e.port = event->port;
        e.channel = event->channel;
        e.message = interaction::MidiKind(event->message);
        e.number = event->number;
        e.argument = event->argument;
        e.value = event->value;
        for (std::size_t c = 0; c < 4; ++c) e.color[c] = event->color[c];
        e.colorComponents = std::clamp(event->color_components, 0, 4);
        if (e.source == interaction::Source::Device) e.holder = event->holder;
        runner->runner.feed(e);
        return PXS_OK;
    })
}

int pxs_interactions_feed_control(pxs_interactions *runner, const char *path, double value)
{
    const capi::Call call(runner);
    if (!runner || !path) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        runner->runner.feedControlAction(path, value);
        return PXS_OK;
    })
}

int pxs_interactions_step(pxs_interactions *runner, double dt)
{
    const capi::Call call(runner);
    if (!runner || !std::isfinite(dt) || dt < 0) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        runner->runner.step(dt);
        return PXS_OK;
    })
}

int pxs_interactions_reset(pxs_interactions *runner)
{
    const capi::Call call(runner);
    if (!runner) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        return runner->runner.reset() ? PXS_OK : PXS_ERR_REFUSED;
    })
}

int pxs_interactions_set_learning(pxs_interactions *runner, int32_t on, int32_t source)
{
    const capi::Call call(runner);
    if (!runner || source < -1 || source >= interaction::kSourceCount) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        runner->runner.setLearning(on != 0, source < 0 ? std::nullopt : std::optional<interaction::Source>(interaction::Source(source)));
        return PXS_OK;
    })
}

char *pxs_interactions_take_learned(pxs_interactions *runner, double settle_seconds)
{
    const capi::Call call(runner);
    if (!runner) return nullptr;
    PXS_TRY(nullptr, {
        nlohmann::json list = nlohmann::json::array();
        for (const interaction::Event &e : runner->runner.takeLearned(settle_seconds))
            list.push_back({{"source", int(e.source)}, {"address", e.address}, {"port", e.port}, {"channel", e.channel},
                            {"message", int(e.message)}, {"number", e.number}, {"argument", e.argument}, {"value", e.value}, {"holder", e.holder}});
        return duplicate(list.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    })
}

char *pxs_interactions_levels(const pxs_interactions *runner)
{
    const capi::Call call(runner);
    if (!runner) return nullptr;
    PXS_TRY(nullptr, {
        std::vector<interaction::Telemetry> levels;
        runner->runner.sampleLevels(&levels);
        nlohmann::json list = nlohmann::json::array();
        for (const interaction::Telemetry &t : levels) {
            nlohmann::json o{{"id", t.id}, {"input", t.input}, {"output", t.output}, {"curve_input", t.curveInput}, {"met", t.met},
                             {"stages", t.stages}};
            if (t.hasY) {
                o["y_input"] = t.yInput;
                o["y_output"] = t.yOutput;
                o["y_curve_input"] = t.yCurveInput;
                o["y_stages"] = t.yStages;
            }
            list.push_back(std::move(o));
        }
        return duplicate(list.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    })
}

int pxs_interactions_output(const pxs_interactions *runner, uint64_t id, int32_t shared, double *out)
{
    const capi::Call call(runner);
    if (!runner || !out) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const auto v = shared ? runner->runner.sharedOutput(id) : runner->runner.lastOutput(id);
        if (!v) return 0;
        *out = *v;
        return 1;
    })
}

int pxs_interactions_osc_claimed(const pxs_interactions *runner, const char *address)
{
    const capi::Call call(runner);
    if (!runner || !address) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, return runner->runner.oscAddressClaimed(address) ? 1 : 0;)
}

int pxs_interactions_wants_midi(const pxs_interactions *runner)
{
    const capi::Call call(runner);
    if (!runner) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, return runner->runner.wantsMidi() ? 1 : 0;)
}

uint64_t pxs_interactions_dropped(const pxs_interactions *runner) { return runner ? runner->runner.droppedEvents() : 0; }

} // extern "C"
