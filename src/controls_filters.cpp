#include <pxs/core/controls/filter_runner.h>

#include "json_bounded.h"
#include "json_read.h"

#include <algorithm>
#include <cmath>

namespace pxs::core::controls {
namespace {

using jsonread::Json;
namespace filter = pxs::core::filter;

std::string dumpText(const Json &j)
{
    return j.dump(-1, ' ', false, Json::error_handler_t::replace);
}

// The filters as the editor lists them, by group (their group and what they do are the filter module's)
const filter::Kind kOrder[] = {
    filter::Kind::Average, filter::Kind::WeightedAverage, filter::Kind::AttackRelease, filter::Kind::Damper,
    filter::Kind::Physics, filter::Kind::Curve,           filter::Kind::Math,          filter::Kind::Clamp,
    filter::Kind::Steps,   filter::Kind::Remap,           filter::Kind::Threshold,     filter::Kind::Delay,
    filter::Kind::Hold,    filter::Kind::Debounce,        filter::Kind::AutoReturn,    filter::Kind::Speed,
    filter::Kind::Toggle,  filter::Kind::PulseDetection,  filter::Kind::Envelope,
};

std::string aboutOf(filter::Kind kind)
{
    std::string about = filter::about(kind);
    if (kind == filter::Kind::Clamp && !about.empty()) about.pop_back();                   // a sentence that ends with a full stop
    return kind == filter::Kind::Clamp ? about + " (0 to 1 of the tile's range)." : about; // on a tile
}

std::string trimmed(std::string s)
{
    const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

} // namespace

std::vector<interaction::Stage> filtersFromJson(std::string_view json)
{
    std::vector<interaction::Stage> out;
    const Json v = jsonbound::parseBounded(json);
    if (!v.is_array()) return out;
    for (const Json &s : v) {
        if (!s.is_object() || out.size() >= static_cast<std::size_t>(kFiltersMax)) continue;
        if (auto stage = interaction::stageFromJson(dumpText(s))) out.push_back(std::move(*stage));
    }
    return out;
}

std::string filtersToJson(const std::vector<interaction::Stage> &stages)
{
    Json list = Json::array();
    for (const interaction::Stage &s : stages) list.push_back(jsonbound::parseBounded(interaction::toJson(s)));
    return dumpText(list);
}

std::vector<interaction::Stage> cleanFilters(const std::vector<interaction::Stage> &stages)
{
    std::vector<interaction::Stage> out;
    for (interaction::Stage s : stages) {
        if (out.size() >= static_cast<std::size_t>(kFiltersMax)) break;
        for (int w = 0; w < filter::kSettingCount; ++w) {
            const filter::Setting f = filter::setting(s.kind, w);
            if (f.name != nullptr) s.value(w) = std::clamp(s.value(w), f.min, f.max);
        }
        s.name = s.name.substr(0, 40);
        s.adsrControl.clear(); // its own ADSR: a tile has no control to take it from
        out.push_back(std::move(s));
    }
    return out;
}

bool anyFilterOn(const std::vector<interaction::Stage> &stages)
{
    return std::any_of(stages.begin(), stages.end(), [](const interaction::Stage &s) { return s.enabled; });
}

std::string filterCatalog()
{
    Json list = Json::array();
    for (const filter::Kind kind : kOrder) {
        Json settings = Json::array();
        for (int w = 0; w < filter::kSettingCount; ++w) {
            const filter::Setting f = filter::setting(kind, w);
            if (f.name == nullptr) continue;
            settings.push_back(Json{{"id", std::string(1, static_cast<char>('a' + w))},
                                    {"name", f.name},
                                    {"suffix", trimmed(f.suffix)},
                                    {"min", f.min},
                                    {"max", f.max},
                                    {"def", f.def}});
        }
        list.push_back(Json{{"key", filter::key(kind)},
                            {"name", filter::name(kind)},
                            {"group", filter::group(kind)},
                            {"about", aboutOf(kind)},
                            {"settings", settings}});
    }
    Json ops = Json::array();
    for (int k = 0; k < filter::kMathOpCount; ++k) {
        const auto op = static_cast<filter::MathOp>(k);
        ops.push_back(Json{{"key", filter::key(op)}, {"name", filter::name(op)}, {"value", filter::usesValue(op)}});
    }
    struct Preset {
        const char *name;
        int ease;
        bool inverted;
    };
    const Preset presets[] = {{"Linear", 0, false},   {"Ease in", 1, false},   {"Ease out", 2, false}, {"Ease in-out", 3, false},
                              {"Cubic in", 4, false}, {"Cubic out", 5, false}, {"Inverted", 0, true}};
    Json curves = Json::array();
    for (const Preset &p : presets) {
        interaction::Stage s = interaction::Stage::made(filter::Kind::Curve);
        timeline::Key a, b;
        a.t = 0;
        a.v = p.inverted ? 1 : 0;
        a.curve = p.ease;
        b.t = 1;
        b.v = p.inverted ? 0 : 1;
        s.curve = {a, b};
        const Json stage = jsonbound::parseBounded(interaction::toJson(s));
        curves.push_back(Json{{"name", p.name}, {"curve", jsonread::member(stage, "curve")}});
    }
    return dumpText(Json{{"filters", list}, {"ops", ops}, {"curves", curves}, {"max", kFiltersMax}});
}

// ---- the runner

std::optional<double> FilterRunner::input(std::uint64_t id, const std::vector<interaction::Stage> &filters, double x)
{
    if (!std::isfinite(x)) return std::nullopt;
    Run &r = m_runs[id];
    const std::string sig = filtersToJson(filters);
    if (sig != r.signature) {
        r.signature = sig;
        r.chain.filters.clear();
        double patience = 2;
        for (const interaction::Stage &s : filters) {
            r.chain.filters.push_back(s);
            if (s.enabled) patience = std::max(patience, 2 + s.a + s.b);
        }
        r.patience = std::min(patience, 70.0); // Delay, Hold, Auto Return: as long as they take
    }
    r.processor.input(r.chain, std::clamp(x, 0.0, 1.0));
    const std::optional<double> out = r.processor.step(r.chain, 0.0);
    r.live = r.chain.movesOverTime();
    r.quiet = 0;
    if (!out) return std::nullopt;
    r.last = std::clamp(*out, 0.0, 1.0);
    return r.last;
}

std::vector<std::pair<std::uint64_t, double>> FilterRunner::step(double dt)
{
    std::vector<std::pair<std::uint64_t, double>> moved;
    for (auto &[id, r] : m_runs) {
        if (!r.live) continue;
        const std::optional<double> out = r.processor.step(r.chain, dt);
        const double v = out ? std::clamp(*out, 0.0, 1.0) : r.last;
        if (out && std::abs(v - r.last) > 1e-6) {
            r.last = v;
            r.quiet = 0;
            moved.emplace_back(id, v);
        } else {
            r.quiet += dt;
            if (r.quiet > r.patience) r.live = false;
        }
    }
    return moved;
}

std::optional<FilterTrace> FilterRunner::trace(std::uint64_t id) const
{
    const auto it = m_runs.find(id);
    if (it == m_runs.end() || !it->second.processor.level()) return std::nullopt;
    return FilterTrace{*it->second.processor.level(), it->second.processor.stageOutputs()};
}

bool FilterRunner::active() const
{
    return std::any_of(m_runs.begin(), m_runs.end(), [](const auto &r) { return r.second.live; });
}

} // namespace pxs::core::controls
