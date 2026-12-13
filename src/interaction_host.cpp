// The host's defaults: what an application that gives nothing of a hook gets (pxs/core/interaction/runner.h).
#include "interaction_runner_detail.h"

#include <algorithm>
#include <cmath>

namespace pxs::core::interaction {

Host::~Host() = default;
bool Host::writable(std::uint64_t) const { return true; }
void Host::written(std::uint64_t, const std::string &) {}
bool Host::writeOutput(const std::string &, double, bool) { return false; }
bool Host::rewritesEachFrame(const std::string &) const { return false; }
void Host::sendOsc(const Consequence &, double) {}
double Host::audioBand(bool, double, double) { return 0; }
double Host::audioLevel(bool) { return 0; }
double Host::audioOnset(bool) { return 0; }
OnsetFlux Host::audioFlux(bool) { return {}; }
bool Host::adsr(const std::string &, std::array<double, 4> *) const { return false; }
void Host::fired(std::uint64_t, bool) {}

namespace {

// What a number means for the declared type of its target; an action takes none.
Value eventValue(const Info &declared, double v)
{
    switch (declared.type) {
    case Info::Type::Bool: return Value(v >= 0.5);
    case Info::Type::Choice:
        if (declared.choices.empty()) return Value(std::string());
        return Value(declared.choices[std::size_t(std::clamp(int(std::lround(v)), 0, int(declared.choices.size()) - 1))]);
    default: return declared.isNumber() ? Value(v) : Value();
    }
}

} // namespace

bool Host::setEventValue(std::uint64_t holder, const std::string &path, double v)
{
    if (holder && !writable(holder)) return false;
    Info declared;
    if (!info(holder, path, &declared)) return false;
    if (!(declared.access & Info::Write) || declared.type == Info::Type::Text) return false;
    const bool wrote = write(holder, path, eventValue(declared, v));
    if (wrote && holder) written(holder, path); // a fade running on it lets go
    return wrote;
}

void Host::runConsequence(const Consequence &c, double sourceValue)
{
    if (c.sendsOsc()) {
        sendOsc(c, sourceValue);
        return;
    }
    const bool osc = startsWith(c.path, "output/osc/");
    if (!c.holder && writeOutput(c.path, osc ? sourceValue : c.value, true)) return;
    written(c.holder, c.path);
    setEventValue(c.holder, c.path, c.value);
}

} // namespace pxs::core::interaction
