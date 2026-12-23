// The client side of the tree: what a device answers to GET / read as a tree, with the server's own rule for a node with a value.
#include <pxs/core/oscquery/description.h>
#include <pxs/core/oscquery/remote.h>
#include <pxs/core/tree/model.h>

#include "check.h"
#include "golden.h"

#include <algorithm>

using namespace pxs::core;
using namespace pxs::core::tree;
using namespace pxs::core::oscquery;

namespace {

const char *kDevice = R"({
  "FULL_PATH": "/", "ACCESS": 0,
  "CONTENTS": {
    "color": {"FULL_PATH": "/color", "ACCESS": 0, "CONTENTS": {
      "tint": {"FULL_PATH": "/color/tint", "TYPE": "f", "ACCESS": 3, "VALUE": [0.25], "DEFAULT_VALUE": [0.0],
               "RANGE": [{"MIN": -100, "MAX": 100}], "CONTENTS": {
        "enable": {"FULL_PATH": "/color/tint/enable", "TYPE": "T", "ACCESS": 3, "VALUE": [true]}}},
      "add": {"FULL_PATH": "/color/add", "TYPE": "fff", "ACCESS": 3, "VALUE": [0.1, 0.2, 0.3],
              "RANGE": [{"MIN": 0, "MAX": 1}, {"MIN": 0, "MAX": 1}, {"MIN": 0, "MAX": 1}], "CONTENTS": {
        "r": {"FULL_PATH": "/color/add/r", "TYPE": "f", "ACCESS": 3, "VALUE": [0.1]}}}}},
    "blend": {"FULL_PATH": "/blend", "TYPE": "s", "ACCESS": 3, "VALUE": ["add"], "RANGE": [{"VALS": ["normal", "add"]}]},
    "go": {"FULL_PATH": "/go", "TYPE": "N", "ACCESS": 2},
    "peak": {"FULL_PATH": "/peak", "TYPE": "f", "ACCESS": 1}
  }})";

void aValueThatHoldsNodesIsAParameter()
{
    RemoteTree t;
    CHECK(t.load(kDevice) && t.loaded());
    const RemoteNode *tint = t.find("/color/tint");
    CHECK(tint && tint->hasValue() && !tint->isContainer() && tint->children.size() == 1);
    CHECK(t.find("/color")->isContainer());
    ParamInfo info;
    CHECK(tint->toParamInfo(&info) && info.type == ParamInfo::Type::Float && info.min == -100 && info.max == 100);
    CHECK(info.defaultValue.number().value_or(9) == 0.0); // announced, not guessed from VALUE
    CHECK(tint->value.size() == 1 && tint->value[0].number().value_or(9) == 0.25);
    CHECK(t.find("/color/tint/enable")->hasValue());
    const std::vector<std::string> leaves = t.leaves();
    CHECK(std::find(leaves.begin(), leaves.end(), "/color/tint") != leaves.end());
    CHECK(std::find(leaves.begin(), leaves.end(), "/color") == leaves.end());
}

void whatIsNotAParameter()
{
    RemoteTree t;
    t.load(kDevice);
    ParamInfo info;
    CHECK(!t.find("/color/add")->toParamInfo(&info)); // three arguments: not one parameter (its r, g, b are)
    CHECK(t.find("/color/add")->hasValue() && t.find("/color/add")->range.size() == 3);
    CHECK(t.find("/blend")->toParamInfo(&info) && info.type == ParamInfo::Type::Choice && info.choices.size() == 2);
    CHECK(t.find("/go")->kind == "action" && t.find("/go")->toParamInfo(&info) && info.type == ParamInfo::Type::Trigger);
    CHECK(t.find("/peak")->kind == "signal" && t.find("/peak")->toParamInfo(&info) && info.signal);
    CHECK(!t.find("/color/tint")->toParamInfo(&info) == false);
    info = ParamInfo();
    t.find("/blend")->toParamInfo(&info);
    CHECK(info.defaultValue.isNil()); // no DEFAULT_VALUE: nothing to reset to
}

void momentaryActions()
{
    for (const auto &vector : golden::lines("oscquery-action")) {
        RemoteTree tree;
        CHECK(tree.load(vector[2]));
        const RemoteNode &node = tree.root();
        const bool expected = vector[1] == "1";
        CHECK_EQ(isMomentaryAction(node.type, node.access), expected);
        ParamInfo info;
        CHECK_EQ(node.toParamInfo(&info) && info.action, expected);
        if (expected) {
            CHECK(info.action && info.type == ParamInfo::Type::Trigger);
            CHECK(info.access & ParamInfo::Write);
        }
    }
}

// What has no value but is only read (a signal "N") is a Trigger nobody sets; one that is not even read (ACCESS 0) is nothing
void signalsWithNoValue()
{
    RemoteTree t;
    CHECK(t.load(R"({"FULL_PATH": "/", "CONTENTS": {
      "hit": {"FULL_PATH": "/hit", "TYPE": "N", "ACCESS": 1},
      "off": {"FULL_PATH": "/off", "TYPE": "N", "ACCESS": 0}}})"));
    ParamInfo info;
    CHECK(t.find("/hit")->toParamInfo(&info) && info.type == ParamInfo::Type::Trigger && !info.action && info.signal && info.access == ParamInfo::Read);
    CHECK(!t.find("/off")->toParamInfo(&info));
}

// OSC 1.0's alternate string (S) is words as s is: a choice with VALS, text without
void alternateStrings()
{
    RemoteTree t;
    CHECK(t.load(R"({"FULL_PATH": "/", "CONTENTS": {
      "name": {"FULL_PATH": "/name", "TYPE": "S", "ACCESS": 3, "VALUE": ["intro"]},
      "mode": {"FULL_PATH": "/mode", "TYPE": "S", "ACCESS": 3, "RANGE": [{"VALS": ["a", "b"]}]}}})"));
    ParamInfo info;
    CHECK(t.find("/name")->toParamInfo(&info) && info.type == ParamInfo::Type::Text && (info.access & ParamInfo::Write));
    CHECK(t.find("/mode")->toParamInfo(&info) && info.type == ParamInfo::Type::Choice && info.choices.size() == 2);
}

// A device is not trusted to give an ACCESS that fits an int: it is kept within 0..3, never converted blindly (undefined past the range)
void accessOfAnySize()
{
    RemoteTree t;
    CHECK(t.load(R"({"FULL_PATH": "/", "CONTENTS": {
      "a": {"FULL_PATH": "/a", "TYPE": "f", "ACCESS": 1e300, "VALUE": [0]},
      "b": {"FULL_PATH": "/b", "TYPE": "f", "ACCESS": -1e300, "VALUE": [0]},
      "c": {"FULL_PATH": "/c", "TYPE": "f", "ACCESS": 2.9, "VALUE": [0]}}})"));
    CHECK(t.find("/a")->access == 3 && t.find("/b")->access == 0 && t.find("/c")->access == 2);
}

// What the proposal lets a device write: one range and one unit for every argument, a null for "none", what an argument is, tags
void oneValueForEveryArgument()
{
    RemoteTree t;
    CHECK(t.load(R"({"FULL_PATH": "/", "CONTENTS": {"p": {"FULL_PATH": "/p", "TYPE": "ff", "ACCESS": 3,
      "RANGE": {"MIN": 0, "MAX": 1}, "UNIT": "distance.m", "VALUE": [0.5, 0.25],
      "EXTENDED_TYPE": ["position.cartesian.x", null], "TAGS": ["a"], "DEFAULT_VALUE": [0.5, 0.5]}}})"));
    const auto *n = t.find("/p");
    CHECK(n && n->range.size() == 2 && n->range[1].max && n->range[1].max->number().value_or(0) == 1);
    CHECK(n && n->unit == std::vector<std::string>({"distance.m", "distance.m"}));
    CHECK(n && n->extendedType == std::vector<std::string>({"position.cartesian.x", ""}) && n->tags == std::vector<std::string>{"a"});
    CHECK(n && n->defaultValue.size() == 2 && n->value.size() == 2);
}

// A colour published one node each: "/color/r" says "color.rgb.r", and a view of it is a view of the whole colour
void aChannelOfAColour()
{
    RemoteTree t;
    CHECK(t.load(R"({"FULL_PATH": "/", "CONTENTS": {"color": {"FULL_PATH": "/color", "CONTENTS": {
      "r": {"FULL_PATH": "/color/r", "TYPE": "f", "ACCESS": 3, "EXTENDED_TYPE": "color.rgb.r"},
      "b": {"FULL_PATH": "/color/b", "TYPE": "f", "ACCESS": 3, "EXTENDED_TYPE": "color.rgb.b"},
      "x": {"FULL_PATH": "/color/x", "TYPE": "f", "ACCESS": 3, "EXTENDED_TYPE": "color.rgb.r"}}}}})"));
    ParamInfo info;
    CHECK(t.find("/color/r")->toParamInfo(&info) && info.colorComponent == 0);
    CHECK(t.find("/color/b")->toParamInfo(&info) && info.colorComponent == 2);
    CHECK(t.find("/color/x")->toParamInfo(&info) && info.colorComponent == -1); // its name is not its channel's
}

void valuesAreFollowed()
{
    RemoteTree t;
    t.load(kDevice);
    const std::string before = t.signature();
    CHECK(t.setValueJson("/color/tint", "[0.75]") && t.find("/color/tint")->value[0].number().value_or(9) == 0.75);
    CHECK(t.setValueJson("/color/add", "[0.5, 0.6, 0.7]") && t.find("/color/add")->value.size() == 3);
    CHECK(!t.setValueJson("/nope", "[1]") && !t.setValueJson("/color/tint", "not json"));
    // every value told is counted, also one that does not change: a signal with no value is seen by its count
    const auto hitsBefore = t.find("/color/tint")->hits;
    CHECK(t.setValueJson("/color/tint", "[0.75]") && t.find("/color/tint")->hits == hitsBefore + 1);
    CHECK(t.setValue("/color/tint", {}) && t.find("/color/tint")->hits == hitsBefore + 2);
    CHECK_EQ(t.signature(), before); // the signature is of what the tree is made of, not of its values
}

void whatAServerSaysIsWhatAClientReads()
{
    Tree server;
    auto level = std::make_unique<Parameter>("level", "Level", Parameter::Type::Float);
    double v = 0.4;
    level->range(0, 2).byDefault(Value(1.0)).bind([&] { return Value(v); }, [&](const Value &x) { v = x.number().value_or(0.0); });
    server.add("/mix/level", std::move(level));
    server.add("/mix/level/mute").type = "T"; // a value that holds a node
    server.find("/mix/level/mute")->access = 3;
    RemoteTree client;
    CHECK(client.load(describeJson(server)));
    const RemoteNode *n = client.find("/mix/level");
    ParamInfo info;
    CHECK(n && n->hasValue() && n->children.count("mute") == 1);
    CHECK(n->toParamInfo(&info) && info.max == 2 && info.defaultValue.number().value_or(9) == 1.0);
    CHECK(n->value.size() == 1 && n->value[0].number().value_or(9) == 0.4);
    const std::string json = remoteNodeJson(client, "/mix/level");
    CHECK(json.find("\"hasValue\":true") != std::string::npos && json.find("\"param\"") != std::string::npos);
    CHECK_EQ(remoteNodeJson(client, "/nothing"), std::string("{}"));
}

} // namespace

// A value shared by every argument is not copied once per character of a TYPE as long as a device likes
static void sharedByAnyNumberOfArguments()
{
    RemoteTree t;
    CHECK(t.load(R"({"CONTENTS":{"a":{"TYPE":")" + std::string(100000, 'f') + R"(","CLIPMODE":"both","RANGE":{"VALS":["x","y"]}}}})"));
    const RemoteNode *n = t.find("/a");
    CHECK(n && n->clip.size() == 64 && n->range.size() == 64);
}

int main()
{
    accessOfAnySize();
    sharedByAnyNumberOfArguments();
    Tree live;
    auto &gain = live.add("/gain");
    gain.type = "f";
    gain.access = 3;
    gain.get = [] { return ValueList{0.25f}; };
    gain.range = {ArgRange{0.f, 1.f, {}, {}}};
    gain.step = 0.125;
    gain.unit = {"distance.m"};
    gain.clip = "both";
    gain.locked = true;
    RemoteTree mirror;
    CHECK(mirror.load(describeJson(live)));
    const auto *n = mirror.find("/gain");
    ParamInfo info;
    CHECK(n && n->locked && n->toParamInfo(&info) && info.step == 0.125);
    CHECK(n && n->unit == gain.unit && n->clip == std::vector<std::string>{"both"});
    const auto before = mirror.signature();
    gain.step = 0.25;
    CHECK(mirror.load(describeJson(live)) && mirror.signature() != before);
    CHECK(mirror.load(R"({"FULL_PATH":"/","TYPE":"[ff]","RANGE":[[{"MIN":0},{"MAX":1}]]})"));
    const auto nested = mirror.signature();
    CHECK(remoteNodeJson(mirror, "/").find(R"("range":[[{"MIN":0.0},{"MAX":1.0}]])") != std::string::npos);
    CHECK(mirror.load(R"({"FULL_PATH":"/","TYPE":"[ff]","RANGE":[[{"MIN":0},{"MAX":2}]]})"));
    CHECK(mirror.signature() != nested);
    aValueThatHoldsNodesIsAParameter();
    whatIsNotAParameter();
    momentaryActions();
    signalsWithNoValue();
    alternateStrings();
    oneValueForEveryArgument();
    aChannelOfAColour();
    valuesAreFollowed();
    whatAServerSaysIsWhatAClientReads();
    // Wide namespaces exercise both tree indexing and repeated value lookups.
    std::string json = R"({"FULL_PATH":"/","CONTENTS":{)";
    for (int i = 0; i < 20000; ++i) {
        const auto key = std::to_string(i);
        if (i) json += ',';
        json += "\"" + key + R"(":{"FULL_PATH":"/)" + key + R"(","TYPE":"f","ACCESS":3,"VALUE":[0]})";
    }
    RemoteTree wide;
    CHECK(wide.load(json + "}}"));
    CHECK(wide.leaves().size() == 20000);
    const auto structure = wide.signature();
    const std::vector<Value> one(1, Value(1.0)); // not a braced list in the loop: GCC 15 calls it uninitialized
    for (int i = 0; i < 20000; ++i) CHECK(wide.setValue("/" + std::to_string(i), one));
    CHECK(wide.signature() == structure);
    CHECK(wide.load(R"({"FULL_PATH":"/"})"));
    CHECK(!wide.find("/19999"));
    return pxs_test::finish("remote");
}
