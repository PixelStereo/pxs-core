// A JSON text from outside may nest as deep as its size allows: copying a value and walking it recurse, so every reader refuses past a limit
// first. Without it a few hundred kilobytes of '[' overflow the stack of the process.
#include <pxs/core/animation/animation.h>
#include <pxs/core/device/device.h>
#include <pxs/core/oscquery/client.h>
#include <pxs/core/oscquery/remote.h>
#include <pxs/core/tree/preset.h>

#include "check.h"

#include <string>

using namespace pxs::core;

namespace {

constexpr int kDeep = 500000; // past any stack (8 MiB: 16 bytes a level), small enough to build quickly

std::string nested(int depth, const std::string &inner = "")
{
    return std::string(std::size_t(depth), '[') + inner + std::string(std::size_t(depth), ']');
}

std::string node(const std::string &field)
{
    return R"({"FULL_PATH":"/","CONTENTS":{"x":{"FULL_PATH":"/x","TYPE":"f","ACCESS":3,)" + field + "}}}";
}

void aRemoteTreeRefusesWhatIsTooDeep()
{
    oscquery::RemoteTree t;
    CHECK(t.load(node(R"("VALUE":[1.5])"))); // the shallow one still loads
    CHECK(t.load(node(R"("VALUE":)" + nested(40, "1")))); // and so does a reasonable nesting
    CHECK(!t.load(node(R"("VALUE":)" + nested(kDeep))));
    CHECK(!t.load(node(R"("RANGE":)" + nested(kDeep))));
    CHECK(!t.load(node(R"("DEFAULT_VALUE":)" + nested(kDeep))));
    CHECK(!t.setValueJson("/x", nested(kDeep)));
}

void aClientRefusesWhatIsTooDeep()
{
    CHECK(oscquery::parseHostInfo(R"({"NAME":"a","OSC_PORT":9000})", 80).has_value());
    CHECK(!oscquery::parseHostInfo(R"({"NAME":"a","X":)" + nested(kDeep) + "}", 80).has_value());
    CHECK(!oscquery::saysTreeChanged(R"({"COMMAND":"PATH_ADDED","X":)" + nested(kDeep) + "}"));
    CHECK(oscquery::saysTreeChanged(R"({"COMMAND":"PATH_ADDED","DATA":"/a"})"));
}

void aPresetRefusesWhatIsTooDeep()
{
    const auto p = tree::Preset::fromJson(R"({"id":"a","values":{"/x":)" + nested(kDeep) + "}}");
    CHECK(p.id.empty() && p.values.empty()); // all or nothing
    CHECK(tree::Preset::fromJson(R"({"id":"a","values":{"/x":[1]}})").id == "a");
}

void aDeviceRefusesWhatIsTooDeep()
{
    CHECK(!device::endpointFromJson(R"({"id":"a","x":)" + nested(kDeep) + "}"));
}

void anAnimationRefusesWhatIsTooDeep()
{
    CHECK(!animation::animationFromJson(R"({"x":)" + nested(kDeep) + "}"));
}

} // namespace

int main()
{
    aRemoteTreeRefusesWhatIsTooDeep();
    aClientRefusesWhatIsTooDeep();
    aPresetRefusesWhatIsTooDeep();
    aDeviceRefusesWhatIsTooDeep();
    anAnimationRefusesWhatIsTooDeep();
    return pxs_test::finish("json_depth");
}
