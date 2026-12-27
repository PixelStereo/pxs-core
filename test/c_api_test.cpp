// The C interface, called as a C program would: nothing but pxs/c/pxs.h.
#include <pxs/c/pxs.h>

#include "check.h"

#include <pxs/core/websocket/frame.h> // a client's frames, for the controls page

#include <cmath>
#include <cstdint>
#include <limits>
#include <cstring>
#include <string>
#include <vector>

namespace {

pxs_value number(double d)
{
    pxs_value v{};
    v.kind = PXS_DOUBLE;
    v.number = d;
    return v;
}
pxs_value text(const char *s)
{
    pxs_value v{};
    v.kind = PXS_STRING;
    v.data = reinterpret_cast<const uint8_t *>(s);
    v.size = std::strlen(s);
    return v;
}
pxs_value whole(int64_t n)
{
    pxs_value v{};
    v.kind = PXS_INT32;
    v.integer = n;
    return v;
}

void general()
{
    CHECK_EQ(pxs_api_version(), PXS_C_API_VERSION);
    CHECK(std::strlen(pxs_version()) >= 5);
    pxs_free(nullptr); // fine
}

void oscRoundTrip()
{
    uint8_t *bytes = nullptr;
    size_t size = 0;
    const pxs_value args[] = {whole(7), number(0.5), text("h\xC3\xA9")};
    CHECK_EQ(pxs_osc_encode("/mix/level", "ifs", args, 3, &bytes, &size), PXS_OK);
    CHECK(bytes && size > 0 && size % 4 == 0);

    int status = 99;
    pxs_osc_packet *packet = pxs_osc_decode(bytes, size, &status);
    CHECK(packet && status == PXS_OK);
    CHECK_EQ(pxs_osc_packet_count(packet), size_t(1));
    CHECK_EQ(std::string(pxs_osc_message_address(packet, 0)), std::string("/mix/level"));
    CHECK_EQ(std::string(pxs_osc_message_types(packet, 0)), std::string("ifs"));
    CHECK_EQ(pxs_osc_message_argc(packet, 0), size_t(3));
    pxs_value v;
    CHECK(pxs_osc_message_arg(packet, 0, 0, &v) == PXS_OK && v.kind == PXS_INT32 && v.integer == 7);
    CHECK(pxs_osc_message_arg(packet, 0, 1, &v) == PXS_OK && v.kind == PXS_FLOAT && v.number == 0.5);
    CHECK(pxs_osc_message_arg(packet, 0, 2, &v) == PXS_OK && v.kind == PXS_STRING && std::string(reinterpret_cast<const char *>(v.data), v.size) == "h\xC3\xA9");
    CHECK(pxs_osc_message_arg(packet, 0, 3, &v) == PXS_ERR_ARGUMENT && pxs_osc_message_arg(packet, 1, 0, &v) == PXS_ERR_ARGUMENT);
    CHECK(pxs_osc_message_address(packet, 1) == nullptr && pxs_osc_message_types(packet, 1) == nullptr && pxs_osc_message_argc(packet, 1) == 0);
    pxs_osc_packet_free(packet);

    // refused packets: a status, never a crash
    CHECK(pxs_osc_decode(bytes, 3, &status) == nullptr && status == PXS_ERR_MALFORMED);
    CHECK(pxs_osc_decode(nullptr, 5, &status) == nullptr && status == PXS_ERR_ARGUMENT);
    CHECK(pxs_osc_decode(bytes, 0, nullptr) == nullptr); // a NULL status is fine
    pxs_free(bytes);

    uint8_t *none = nullptr;
    size_t n = 0;
    CHECK_EQ(pxs_osc_encode(nullptr, "", nullptr, 0, &none, &n), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_osc_encode("/a", "i", nullptr, 1, &none, &n), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_osc_encode("/a", "", nullptr, 0, &none, &n), PXS_OK); // no argument, no value
    pxs_free(none);
}

struct Device {
    double level = 0.25;
    bool on = false;
    std::string mode = "a";
    std::string modeText;
    int goes = 0;
    int lastCue = -1;
    int resets = 0;
    std::vector<std::vector<uint8_t>> told;
};

int getLevel(void *u, pxs_value *out)
{
    *out = number(static_cast<Device *>(u)->level);
    return 0;
}
int setLevel(void *u, const pxs_value *in)
{
    static_cast<Device *>(u)->level = in->number;
    return 0;
}
int getOn(void *u, pxs_value *out)
{
    out->kind = PXS_BOOL;
    out->boolean = static_cast<Device *>(u)->on ? 1 : 0;
    return 0;
}
int setOn(void *u, const pxs_value *in)
{
    static_cast<Device *>(u)->on = in->boolean != 0;
    return 0;
}
int getMode(void *u, pxs_value *out)
{
    Device *d = static_cast<Device *>(u);
    out->kind = PXS_STRING;
    out->data = reinterpret_cast<const uint8_t *>(d->mode.c_str());
    out->size = d->mode.size();
    return 0;
}
int setMode(void *u, const pxs_value *in)
{
    static_cast<Device *>(u)->mode.assign(reinterpret_cast<const char *>(in->data), in->size);
    return 0;
}
int goTo(void *u, const pxs_value *args, size_t argc)
{
    Device *d = static_cast<Device *>(u);
    if (argc != 1) return 1;
    d->lastCue = int(args[0].kind == PXS_INT32 || args[0].kind == PXS_INT64 ? args[0].integer : int64_t(args[0].number));
    ++d->goes;
    return 0;
}
int reset(void *u, const pxs_value *)
{
    ++static_cast<Device *>(u)->resets;
    return 0;
}
void hear(void *u, const uint8_t *packet, size_t size) { static_cast<Device *>(u)->told.emplace_back(packet, packet + size); }

std::vector<uint8_t> message(const char *address, const char *types, const std::vector<pxs_value> &args)
{
    uint8_t *bytes = nullptr;
    size_t size = 0;
    CHECK_EQ(pxs_osc_encode(address, types, args.data(), args.size(), &bytes, &size), PXS_OK);
    std::vector<uint8_t> out(bytes, bytes + size);
    pxs_free(bytes);
    return out;
}

void theAddressSpace()
{
    Device d;
    pxs_tree *tree = pxs_tree_new();
    CHECK(tree != nullptr);
    pxs_tree_set_output(tree, hear, &d);
    const char *keys[] = {"a", "b", "c"};
    CHECK_EQ(pxs_tree_add_parameter(tree, "/mix/level", "Level", PXS_PARAM_FLOAT, 0, 1, nullptr, 0, getLevel, setLevel, &d), PXS_OK);
    CHECK_EQ(pxs_tree_add_parameter(tree, "/mix/on", "On", PXS_PARAM_BOOL, 0, 1, nullptr, 0, getOn, setOn, &d), PXS_OK);
    CHECK_EQ(pxs_tree_add_parameter(tree, "/osc/mode", "Mode", PXS_PARAM_CHOICE, 0, 0, keys, 3, getMode, setMode, &d), PXS_OK);
    CHECK_EQ(pxs_tree_add_parameter(tree, "/osc/reset", "Reset", PXS_PARAM_TRIGGER, 0, 0, nullptr, 0, nullptr, reset, &d), PXS_OK);
    CHECK_EQ(pxs_tree_add_action(tree, "/show/go", "i", goTo, &d), PXS_OK);
    CHECK_EQ(pxs_tree_add_signal(tree, "/detect/peak", "f"), PXS_OK);
    CHECK_EQ(pxs_tree_add_parameter(tree, "/x", "X", 99, 0, 1, nullptr, 0, nullptr, nullptr, nullptr), PXS_ERR_ARGUMENT);
    // The root and a relative address are not declared; nothing of the tree changed by trying
    for (const char *bad : {"", "/", "//", "x/y"}) {
        pxs_node node{};
        node.path = bad;
        node.types = "f";
        node.access = 3;
        CHECK_EQ(pxs_tree_add_node(tree, &node), PXS_ERR_ARGUMENT);
        CHECK_EQ(pxs_tree_add_action(tree, bad, "N", goTo, &d), PXS_ERR_ARGUMENT);
        CHECK_EQ(pxs_tree_add_signal(tree, bad, "N"), PXS_ERR_ARGUMENT);
        CHECK_EQ(pxs_tree_add_parameter(tree, bad, "X", PXS_PARAM_FLOAT, 0, 1, nullptr, 0, getLevel, setLevel, &d), PXS_ERR_ARGUMENT);
    }
    pxs_node odd{};
    odd.path = "/odd";
    odd.types = "f";
    odd.access = 7; // only 1, 2 and 3 (and 0: no value) mean something
    CHECK_EQ(pxs_tree_add_node(tree, &odd), PXS_ERR_ARGUMENT);
    int rootStatus = 0;
    char *rootJson = pxs_oscquery_answer(tree, "t", 9000, "GET", "/", &rootStatus);
    CHECK(rootJson && rootStatus == 200 && std::string(rootJson).rfind("{\"ACCESS\":0,", 0) == 0); // the root is still no value
    pxs_free(rootJson);

    // OSC in: applied, held within the limits
    auto in = message("/mix/level", "f", {number(9.0)});
    CHECK_EQ(pxs_tree_apply_packet(tree, in.data(), in.size()), 1);
    CHECK_EQ(d.level, 1.0);
    in = message("/mix/level", "s", {text("loud")});
    CHECK_EQ(pxs_tree_apply_packet(tree, in.data(), in.size()), 0); // refused: not a number
    in = message("/mix/on", "T", {});
    CHECK_EQ(pxs_tree_apply_packet(tree, in.data(), in.size()), 1);
    in = message("/osc/mode", "s", {text("B")});
    CHECK_EQ(pxs_tree_apply_packet(tree, in.data(), in.size()), 1);
    CHECK_EQ(d.mode, std::string("b"));
    in = message("/osc/reset", "", {});
    CHECK_EQ(pxs_tree_apply_packet(tree, in.data(), in.size()), 1);
    CHECK_EQ(d.resets, 1);
    in = message("/show/go", "i", {whole(3)});
    CHECK_EQ(pxs_tree_apply_packet(tree, in.data(), in.size()), 1);
    CHECK(d.goes == 1 && d.lastCue == 3);
    in = message("/mix/*", "f", {number(0.5)});
    CHECK(pxs_tree_apply_packet(tree, in.data(), in.size()) >= 1); // a pattern
    const uint8_t garbage[] = {1, 2, 3};
    CHECK_EQ(pxs_tree_apply_packet(tree, garbage, 3), PXS_ERR_MALFORMED);
    CHECK_EQ(pxs_tree_apply_packet(nullptr, garbage, 3), PXS_ERR_ARGUMENT);

    // OSC out: the feedback of a parameter, a signal
    d.told.clear();
    d.level = 0.75;
    CHECK_EQ(pxs_tree_changed(tree, "/mix/level"), PXS_OK);
    CHECK_EQ(d.told.size(), size_t(1));
    pxs_osc_packet *heard = pxs_osc_decode(d.told[0].data(), d.told[0].size(), nullptr);
    CHECK(heard != nullptr);
    pxs_value v;
    CHECK(heard && pxs_osc_message_arg(heard, 0, 0, &v) == PXS_OK && v.kind == PXS_FLOAT && v.number == 0.75);
    pxs_osc_packet_free(heard);
    const pxs_value peak[] = {number(0.9)};
    CHECK_EQ(pxs_tree_fire(tree, "/detect/peak", peak, 1), PXS_OK);
    CHECK_EQ(d.told.size(), size_t(2));
    CHECK_EQ(pxs_tree_fire(tree, "/mix/level", peak, 1), PXS_ERR_NOT_FOUND); // not a signal
    CHECK_EQ(pxs_tree_changed(tree, "/nowhere"), PXS_ERR_NOT_FOUND);

    // what an OSCQuery client is told
    int status = 0;
    char *body = pxs_oscquery_answer(tree, "App", 9000, "GET", "/mix/level?VALUE", &status);
    CHECK(status == 200 && body && std::string(body) == "{\"VALUE\":[0.75]}");
    pxs_free(body);
    body = pxs_oscquery_answer(tree, "App", 9000, "GET", "/?HOST_INFO", &status);
    CHECK(status == 200 && body && std::string(body).find("\"OSC_PORT\":9000") != std::string::npos);
    pxs_free(body);
    CHECK(pxs_oscquery_answer(tree, "App", 9000, "GET", "/nowhere", &status) == nullptr && status == 404);
    CHECK(pxs_oscquery_answer(tree, "App", 9000, "POST", "/", &status) == nullptr && status == 405);
    CHECK(pxs_oscquery_answer(tree, nullptr, 0, nullptr, "/", &status) == nullptr && status == 400);
    const char *const own[] = {"192.168.1.20", nullptr, "fe80::1"};
    CHECK_EQ(pxs_oscquery_origin_allowed(nullptr, nullptr, 0), 1);
    CHECK_EQ(pxs_oscquery_origin_allowed("http://localhost:8080", nullptr, 0), 1);
    CHECK_EQ(pxs_oscquery_origin_allowed("http://192.168.1.20:8000", own, 3), 1);
    CHECK_EQ(pxs_oscquery_origin_allowed("http://[fe80::1]", own, 3), 1);
    CHECK_EQ(pxs_oscquery_origin_allowed("http://192.168.1.20:8000", nullptr, 0), 0);
    CHECK_EQ(pxs_oscquery_origin_allowed("https://example.com", own, 3), 0);
    CHECK_EQ(pxs_oscquery_origin_allowed("null", own, 3), 0);
    CHECK_EQ(pxs_oscquery_origin_allowed("http://localhost", nullptr, 1), PXS_ERR_ARGUMENT);

    // presets and locks
    char *preset = pxs_preset_capture(tree, "Intro");
    CHECK(preset && std::string(preset).find("\"name\":\"Intro\"") != std::string::npos);
    d.level = 0.1;
    d.on = false;
    CHECK_EQ(pxs_tree_lock(tree, "/mix/on", 1), PXS_OK);
    const int applied = pxs_preset_recall(tree, preset);
    CHECK(applied >= 2); // level and mode (the locked switch keeps its value)
    CHECK(d.level == 0.75 && !d.on);
    pxs_free(preset);
    CHECK_EQ(pxs_tree_lock(tree, "/nowhere", 1), PXS_ERR_NOT_FOUND);
    CHECK_EQ(pxs_preset_recall(tree, "not json"), 0);

    CHECK_EQ(pxs_tree_remove(tree, "/mix/on"), PXS_OK);
    CHECK_EQ(pxs_tree_remove(tree, "/mix/on"), PXS_ERR_NOT_FOUND);
    pxs_tree_set_output(tree, nullptr, nullptr);
    pxs_tree_free(tree);
    pxs_tree_free(nullptr);
}

struct Point {
    double x = 0.5, y = 0.25;
    std::string name = "a";
};
int pointGet(void *u, pxs_value *out, size_t capacity, size_t *count)
{
    auto *p = static_cast<Point *>(u);
    if (capacity < 2) return 1;
    out[0].kind = PXS_DOUBLE;
    out[0].number = p->x;
    out[1].kind = PXS_DOUBLE;
    out[1].number = p->y;
    *count = 2;
    return 0;
}
int pointSet(void *u, const pxs_value *in, size_t count)
{
    auto *p = static_cast<Point *>(u);
    if (count < 2) return 1;
    p->x = in[0].number;
    p->y = in[1].number;
    return 0;
}

void aNodeOfSeveralArguments()
{
    pxs_tree *tree = pxs_tree_new();
    Point point;
    const double lo[2] = {0, 0}, hi[2] = {1, 1};
    pxs_value defaults[2] = {};
    defaults[0].kind = PXS_DOUBLE;
    defaults[0].number = 0.5;
    defaults[1].kind = PXS_DOUBLE;
    defaults[1].number = 0.5;
    pxs_node spec = {};
    spec.path = "/pad/xy";
    spec.types = "ff";
    spec.access = 3;
    spec.description = "A point";
    spec.min = lo;
    spec.max = hi;
    spec.range_count = 2;
    spec.defaults = defaults;
    spec.defaults_count = 2;
    spec.get = pointGet;
    spec.set = pointSet;
    spec.user = &point;
    CHECK_EQ(pxs_tree_add_node(tree, &spec), int(PXS_OK));
    pxs_node child = {};
    child.path = "/pad/xy/x";
    child.types = "f";
    child.access = 1;
    CHECK_EQ(pxs_tree_add_node(tree, &child), int(PXS_OK)); // a value that holds a node
    int status = 0;
    char *body = pxs_oscquery_answer(tree, "t", 9000, "GET", "/pad/xy", &status);
    const std::string json = body ? body : "";
    pxs_free(body);
    CHECK_EQ(status, 200);
    CHECK(json.find("\"TYPE\":\"ff\"") != std::string::npos && json.find("\"VALUE\":[0.5,0.25]") != std::string::npos);
    CHECK(json.find("\"DEFAULT_VALUE\":[0.5,0.5]") != std::string::npos && json.find("\"CONTENTS\"") != std::string::npos);
    const uint8_t *packet = nullptr;
    (void)packet;
    pxs_value args[2] = {};
    args[0].kind = PXS_DOUBLE;
    args[0].number = 0.9;
    args[1].kind = PXS_DOUBLE;
    args[1].number = 0.1;
    uint8_t *bytes = nullptr;
    size_t size = 0;
    CHECK_EQ(pxs_osc_encode("/pad/xy", "ff", args, 2, &bytes, &size), int(PXS_OK));
    CHECK_EQ(pxs_tree_apply_packet(tree, bytes, size), 1);
    pxs_free(bytes);
    CHECK(point.x > 0.89 && point.x < 0.91 && point.y > 0.09 && point.y < 0.11);
    // Declared again, it is what is said now: one range, no default, and the function that wrote it is not called any more
    spec.types = "f";
    spec.access = 1;
    spec.range_count = 1;
    spec.defaults = nullptr;
    spec.set = nullptr;
    CHECK_EQ(pxs_tree_add_node(tree, &spec), int(PXS_OK));
    body = pxs_oscquery_answer(tree, "t", 9000, "GET", "/pad/xy", &status);
    const std::string again = body ? body : "";
    pxs_free(body);
    CHECK(again.find("\"RANGE\":[{\"MAX\":1.0,\"MIN\":0.0}]") != std::string::npos);
    CHECK(again.find("DEFAULT_VALUE") == std::string::npos && again.find("\"CONTENTS\"") != std::string::npos);
    spec.access = 3; // written, but with nothing to write it
    CHECK_EQ(pxs_tree_add_node(tree, &spec), int(PXS_OK));
    CHECK_EQ(pxs_osc_encode("/pad/xy", "f", args, 1, &bytes, &size), int(PXS_OK));
    CHECK_EQ(pxs_tree_apply_packet(tree, bytes, size), 0);
    pxs_free(bytes);
    pxs_tree_free(tree);
}

// What a client sends to write a node, read back
void writesToADevice()
{
    std::uint8_t *bytes = nullptr;
    std::size_t size = 0;
    const auto sent = [&](int status) -> std::string {
        if (status != PXS_OK) return "refused " + std::to_string(status);
        pxs_osc_packet *packet = pxs_osc_decode(bytes, size, nullptr);
        pxs_free(bytes);
        bytes = nullptr;
        if (!packet) return "not OSC";
        std::string said = std::string(pxs_osc_message_address(packet, 0)) + " " + pxs_osc_message_types(packet, 0);
        for (std::size_t i = 0; i < pxs_osc_message_argc(packet, 0); ++i) {
            pxs_value v;
            if (pxs_osc_message_arg(packet, 0, i, &v) != PXS_OK) continue;
            if (v.kind == PXS_INT32) said += " " + std::to_string(v.integer);
        }
        pxs_osc_packet_free(packet);
        return said;
    };
    const std::string malformed = "refused " + std::to_string(PXS_ERR_MALFORMED), refused = "refused " + std::to_string(PXS_ERR_REFUSED);
    pxs_remote *r = pxs_remote_new();
    CHECK_EQ(pxs_remote_load(r, R"({"FULL_PATH":"/","CONTENTS":{"cue":{"FULL_PATH":"/cue","TYPE":"iT","ACCESS":3},)"
                                R"("go":{"FULL_PATH":"/go","TYPE":"N","ACCESS":2},"seen":{"FULL_PATH":"/seen","TYPE":"f","ACCESS":1}}})"),
             int(PXS_OK));
    const auto write = [&](const char *path, const char *values) { return sent(pxs_remote_write(r, path, values, &bytes, &size)); };
    CHECK_EQ(write("/cue", "[2.6,false]"), std::string("/cue iF 3"));
    CHECK_EQ(write("/go", "[]"), std::string("/go N"));
    CHECK_EQ(write("/cue", "[1]"), refused);  // two arguments
    CHECK_EQ(write("/seen", "[1]"), refused); // read only
    CHECK_EQ(write("/cue", "oops"), malformed);
    CHECK_EQ(write("/nothing", "[1]"), "refused " + std::to_string(PXS_ERR_NOT_FOUND));
    CHECK_EQ(sent(pxs_oscquery_write("/a", "i", "[2]", &bytes, &size)), std::string("/a i 2"));
    CHECK_EQ(sent(pxs_oscquery_write("/a", "i", "[]", &bytes, &size)), refused);
    CHECK_EQ(pxs_oscquery_write("/a", "", "[]", &bytes, &size), int(PXS_ERR_ARGUMENT));
    pxs_remote_free(r);
}

void theOtherSide()
{
    pxs_remote *r = pxs_remote_new();
    CHECK(r != nullptr);
    CHECK_EQ(pxs_remote_load(r, "not json"), int(PXS_ERR_MALFORMED));
    const char *device =
        R"({"FULL_PATH":"/","ACCESS":0,"CONTENTS":{"color":{"FULL_PATH":"/color","ACCESS":0,"CONTENTS":{)"
        R"("tint":{"FULL_PATH":"/color/tint","TYPE":"f","ACCESS":3,"VALUE":[0.25],"DEFAULT_VALUE":[0.0],"RANGE":[{"MIN":-100,"MAX":100}],)"
        R"("CONTENTS":{"enable":{"FULL_PATH":"/color/tint/enable","TYPE":"T","ACCESS":3,"VALUE":[true]}}}}}}})";
    CHECK_EQ(pxs_remote_load(r, device), int(PXS_OK));
    char *tint = pxs_remote_node(r, "/color/tint");
    CHECK(tint != nullptr);
    const std::string json = tint ? tint : "";
    pxs_free(tint);
    CHECK(json.find("\"hasValue\":true") != std::string::npos);        // a value that holds a node is a parameter
    CHECK(json.find("\"children\":[\"enable\"]") != std::string::npos);
    CHECK(json.find("\"min\":-100") != std::string::npos && json.find("\"default\":0") != std::string::npos);
    CHECK(pxs_remote_node(r, "/nothing") == nullptr);
    CHECK_EQ(pxs_remote_set_value(r, "/color/tint", "[0.75]"), int(PXS_OK));
    CHECK_EQ(pxs_remote_set_value(r, "/nothing", "[1]"), int(PXS_ERR_NOT_FOUND));
    CHECK_EQ(pxs_remote_set_value(r, "/color/tint", "oops"), int(PXS_ERR_MALFORMED));
    char *after = pxs_remote_node(r, "/color/tint");
    CHECK(after && std::string(after).find("0.75") != std::string::npos);
    pxs_free(after);
    char *leaves = pxs_remote_leaves(r);
    CHECK(leaves && std::string(leaves) == R"(["/color/tint","/color/tint/enable"])");
    pxs_free(leaves);
    pxs_remote *odd = pxs_remote_new();
    CHECK_EQ(pxs_remote_load(odd, R"({"FULL_PATH":"/","CONTENTS":{"a\nb":{"FULL_PATH":"/a\nb","TYPE":"f","ACCESS":3}}})"), int(PXS_OK));
    leaves = pxs_remote_leaves(odd);
    CHECK(leaves && std::string(leaves) == R"(["/a\nb"])");
    pxs_free(leaves);
    pxs_remote_free(odd);
    char *sig = pxs_remote_signature(r);
    CHECK(sig && std::string(sig).find("/color/tint|f|3") != std::string::npos);
    pxs_free(sig);
    pxs_remote_clear(r);
    CHECK(pxs_remote_node(r, "/color/tint") == nullptr);
    pxs_remote_free(r);
    pxs_remote_free(nullptr);
}

void dmx()
{
    pxs_dmx_frame f;
    std::memset(&f, 0, sizeof f);
    f.sacn = 1;
    f.universe = 7;
    f.priority = 100;
    f.sequence = 9;
    f.length = 512;
    std::strcpy(f.name, "Pixel Stereo");
    for (int i = 0; i < 512; ++i) f.values[i] = uint8_t(i);
    uint8_t *bytes = nullptr;
    size_t size = 0;
    CHECK_EQ(pxs_dmx_encode(&f, &bytes, &size), PXS_OK);
    CHECK_EQ(size, size_t(638));
    pxs_dmx_frame back;
    CHECK_EQ(pxs_dmx_decode(bytes, size, 1, &back), PXS_OK);
    CHECK(back.universe == 7 && back.priority == 100 && back.sequence == 9 && std::string(back.name) == "Pixel Stereo" && back.values[300] == static_cast<uint8_t>(300 & 255));
    CHECK_EQ(pxs_dmx_decode(bytes, size, 0, &back), PXS_ERR_MALFORMED); // the other protocol
    pxs_free(bytes);
    f.universe = 0; // out of range for sACN
    CHECK_EQ(pxs_dmx_encode(&f, &bytes, &size), PXS_ERR_ARGUMENT);
    f.sacn = 0;
    f.universe = 5;
    f.length = 10;
    CHECK_EQ(pxs_dmx_encode(&f, &bytes, &size), PXS_OK);
    CHECK_EQ(size, size_t(28));
    CHECK(pxs_dmx_decode(bytes, size, 0, &back) == PXS_OK && back.universe == 5 && back.length == 10);
    pxs_free(bytes);
    CHECK_EQ(pxs_dmx_decode(nullptr, 0, 0, &back), PXS_ERR_ARGUMENT);
}

void midi()
{
    uint8_t *bytes = nullptr;
    size_t size = 0;
    CHECK_EQ(pxs_midi_build(0, 3, 7, 1.0, &bytes, &size), PXS_OK);
    CHECK(size == 3 && bytes[0] == 0xB2 && bytes[1] == 7 && bytes[2] == 127);
    pxs_midi_message m;
    CHECK(pxs_midi_parse(bytes, size, &m) == PXS_OK && m.kind == 0 && m.channel == 3 && m.number == 7 && m.value == 1.0);
    pxs_free(bytes);
    CHECK_EQ(pxs_midi_build(2, 1, 60, 0, &bytes, &size), PXS_OK); // note off
    CHECK(pxs_midi_parse(bytes, size, &m) == PXS_OK && m.kind == 1 && m.value == 0.0);
    pxs_free(bytes);
    CHECK_EQ(pxs_midi_build(9, 1, 0, 0, &bytes, &size), PXS_ERR_ARGUMENT);
    const uint8_t clock[] = {0xF8};
    CHECK_EQ(pxs_midi_parse(clock, 1, &m), PXS_ERR_MALFORMED);
}

void websocket()
{
    char *key = pxs_websocket_accept_key("dGhlIHNhbXBsZSBub25jZQ==");
    CHECK(key && std::string(key) == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    pxs_free(key);
    CHECK(pxs_websocket_accept_key(nullptr) == nullptr);
}

void filters()
{
    CHECK_EQ(pxs_filter_count(), 19);
    CHECK(std::string(pxs_filter_key(17)) == "return");
    CHECK(std::string(pxs_filter_key(18)) == "physics");
    CHECK(pxs_filter_key(19) == nullptr && pxs_filter_name(-1) == nullptr);
    CHECK_EQ(pxs_filter_from_key("damper"), 4);
    CHECK_EQ(pxs_filter_from_key("nothing"), PXS_ERR_NOT_FOUND);
    CHECK(std::string(pxs_filter_group(4)) == "Smoothing");
    pxs_filter_setting s{};
    CHECK_EQ(pxs_filter_setting_of(4, 1, &s), PXS_OK);
    CHECK(std::string(s.name) == "Damping");
    CHECK_EQ(pxs_filter_setting_of(4, 2, &s), PXS_ERR_NOT_FOUND);
    CHECK_EQ(pxs_math_op_from_key("one_minus"), 12);
    CHECK_EQ(pxs_math_op_apply(2, 3, 2), 6.0);
    CHECK_EQ(pxs_math_op_uses_value(8), 0);

    double at = -1;
    const pxs_curve_key line[] = {{0, 0, 0, 0, 0, 0, 0}, {1, 1, 0, 0, 0, 0, 0}};
    CHECK(pxs_curve_at(line, 2, 0.25, &at) == 1 && std::abs(at - 0.25) < 1e-9);
    CHECK_EQ(pxs_curve_at(line, 0, 0.25, &at), 0);

    pxs_filter_chain *chain = pxs_filter_chain_new();
    double out = -1;
    CHECK_EQ(pxs_filter_chain_step(chain, nullptr, 0, 0.1, &out), 0); // nothing came in yet
    // A Math × 2, then a Curve inverted (1 at 0, 0 at 1)
    const pxs_curve_key keys[] = {{0, 1, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0}};
    pxs_filter_stage stages[2]{};
    stages[0].kind = pxs_filter_from_key("math");
    stages[0].enabled = 1;
    stages[0].a = 2;
    stages[0].op = pxs_math_op_from_key("multiply");
    stages[1].kind = pxs_filter_from_key("curve");
    stages[1].enabled = 1;
    stages[1].op = 2;
    stages[1].curve = keys;
    stages[1].curve_count = 2;
    pxs_filter_chain_input(chain, 0.2);
    CHECK_EQ(pxs_filter_chain_step(chain, stages, 2, 0.01, &out), 1);
    CHECK(std::abs(out - 0.6) < 1e-9);
    size_t n = 0;
    const double *each = pxs_filter_chain_stage_outputs(chain, &n);
    CHECK(n == 2 && each && std::abs(each[0] - 0.4) < 1e-9);
    double v = 0;
    CHECK(pxs_filter_chain_curve_input(chain, &v) == 1 && std::abs(v - 0.4) < 1e-9);
    CHECK(pxs_filter_chain_level(chain, &v) == 1 && v == 0.2);
    stages[1].curve = nullptr; // its keys are taken away: the value goes through
    stages[1].curve_count = 0;
    CHECK_EQ(pxs_filter_chain_step(chain, stages, 2, 0.01, &out), 1);
    CHECK(std::abs(out - 0.4) < 1e-9);
    stages[0].kind = 99;
    CHECK_EQ(pxs_filter_chain_step(chain, stages, 2, 0.01, &out), PXS_ERR_ARGUMENT);
    pxs_filter_chain_reset(chain);
    CHECK_EQ(pxs_filter_chain_level(chain, &v), 0);
    pxs_filter_chain_free(chain);
    pxs_filter_chain_free(nullptr);
}

void physics()
{
    pxs_physics p{};
    pxs_physics_defaults(&p);
    CHECK_EQ(p.mode, 0);
    CHECK_EQ(p.attraction, 120.0);
    p.mode = 1;
    p.rate = 10;
    double pos[] = {0, 0.5}, vel[] = {0, 0};
    const double target[] = {1, 0.5};
    CHECK_EQ(pxs_physics_step(pos, vel, target, 2, 0, nullptr, &p, 1, 0.1), 1);
    CHECK(std::abs(pos[0] - (1 - std::exp(-1.0))) < 1e-9 && pos[1] == 0.5);
    p.rate = 1000;
    pxs_physics_clamp(&p);
    CHECK_EQ(p.rate, 60.0);
    CHECK_EQ(pxs_physics_step(pos, vel, target, 2, 0, nullptr, nullptr, 0, 0.1), PXS_ERR_ARGUMENT);
    // a clock or a number that is not finite is refused, and the numbers stay where they were: they would never come back from it
    const double kept = pos[0], nan = std::numeric_limits<double>::quiet_NaN(), lost[] = {nan, 0.5};
    CHECK_EQ(pxs_physics_step(pos, vel, target, 2, 0, nullptr, &p, 1, nan), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_physics_step(pos, vel, target, 2, 0, nullptr, &p, 1, -0.1), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_physics_step(pos, vel, lost, 2, 0, nullptr, &p, 1, 0.1), PXS_ERR_ARGUMENT);
    CHECK_EQ(pos[0], kept);
    p.rate = nan; // a setting that is not one is its default, as pxs_physics_clamp has it
    CHECK_EQ(pxs_physics_step(pos, vel, target, 2, 0, nullptr, &p, 1, 0.1), 1);
    CHECK(pos[0] > kept && pos[0] < 1);
}


// The interactions through the C interface: a host of callbacks, a track's value through shared filters to two devices (the graph), an
// Action, the learning, all or nothing on a bad document
struct Stage {
    double track = 0.25, a = 0, b = 0;
    int writesA = 0, fires = 0, fired = 0, wrongChoice = 0;
    std::string mode;
    std::vector<std::string> osc;
    pxs_interactions *runner = nullptr; // when set, a write asks the runner to change: made when the step is over
    std::vector<int> asked;
    uint64_t added = 0;
};
int stageInfo(void *, uint64_t holder, const char *path, pxs_interaction_info *out)
{
    static const char *const modes[] = {"off", "slow", "fast"};
    const std::string p(path);
    if (holder == 0 && p == "timelines/main/tracks/dimmer/output") out->type = PXS_PARAM_FLOAT;
    else if ((holder == 1 && p == "a") || (holder == 2 && p == "b")) {
        out->type = PXS_PARAM_FLOAT;
        out->max = 10;
    } else if (holder == 3 && p == "go") out->type = PXS_PARAM_TRIGGER;
    else if (holder == 3 && p == "mode") {
        out->type = PXS_PARAM_CHOICE;
        out->choices = modes;
        out->choice_count = 3;
    } else return 0;
    out->access = 3;
    if (out->step == 0) out->step = 0.001;
    return 1;
}
int stageRead(void *u, uint64_t holder, const char *path, double *out)
{
    const Stage &s = *static_cast<Stage *>(u);
    const std::string p(path);
    if (holder == 0 && p == "timelines/main/tracks/dimmer/output") *out = s.track;
    else if (holder == 1 && p == "a") *out = s.a;
    else if (holder == 2 && p == "b") *out = s.b;
    else if (holder == 3) *out = 0;
    else return 0;
    return 1;
}
int stageWrite(void *u, uint64_t holder, const char *path, const pxs_value *v)
{
    Stage &s = *static_cast<Stage *>(u);
    const std::string p(path);
    if (s.runner && s.asked.empty()) {
        char *error = nullptr;
        s.asked.push_back(pxs_interactions_set(s.runner, R"({"source": "keyboard", "key": "x"})", &s.added)); // joins when the step is over
        s.asked.push_back(pxs_interactions_load(s.runner, "{", &error)); // not a document: answered now
        pxs_free(error);
        error = nullptr;
        s.asked.push_back(pxs_interactions_set_graph(s.runner, "{", &error));
        pxs_free(error);
        s.asked.push_back(pxs_interactions_remove(s.runner, 999999)); // unknown
    }
    if (holder == 1 && p == "a" && v->kind == PXS_DOUBLE) {
        s.a = v->number;
        ++s.writesA;
    } else if (holder == 2 && p == "b" && v->kind == PXS_DOUBLE) s.b = v->number;
    else if (holder == 3 && p == "go" && v->kind == PXS_NIL) ++s.fires;
    else if (holder == 3 && p == "mode" && v->kind == PXS_STRING) s.mode.assign(reinterpret_cast<const char *>(v->data), v->size);
    else {
        ++s.wrongChoice;
        return 0;
    }
    return 1;
}
void stageOsc(void *u, const char *destination, const char *address, const char *arguments, double)
{
    static_cast<Stage *>(u)->osc.push_back(std::string(destination) + " " + address + " " + arguments);
}
void stageFired(void *u, uint64_t, int32_t) { ++static_cast<Stage *>(u)->fired; }

void interactions()
{
    Stage stage;
    pxs_interaction_host host{};
    host.size = sizeof host;
    host.user = &stage;
    host.info = stageInfo;
    host.read = stageRead;
    CHECK(pxs_interactions_new(&host) == nullptr); // write is needed
    host.write = stageWrite;
    host.send_osc = stageOsc;
    host.fired = stageFired;
    pxs_interactions *runner = pxs_interactions_new(&host);
    CHECK(runner != nullptr);
    if (!runner) return;

    // The track's value through its shared filters (× 2), to two devices through the graph, the second with a filter of its own (× 3)
    uint64_t id = 0;
    CHECK_EQ(pxs_interactions_set(runner, R"({"source": "internal", "source_param": "timelines/main/tracks/dimmer/output",
        "shared_filters": [{"type": "math", "op": "multiply", "a": 2}]})", &id), PXS_OK);
    CHECK_EQ(id, uint64_t(1));
    const std::string graph = R"({"version": 1, "nodes": [
        {"id": "10", "kind": 0, "mapping": "1", "settings": {"source": "internal", "source_param": "shared"}},
        {"id": "11", "kind": 2, "settings": {"layer": "1", "param": "a"}},
        {"id": "12", "kind": 2, "settings": {"layer": "2", "param": "b", "filters": [{"type": "math", "op": "multiply", "a": 3}]}}],
        "edges": [{"from": "10", "to": "11"}, {"from": "10", "to": "12"}]})";
    char *error = nullptr;
    CHECK_EQ(pxs_interactions_set_graph(runner, graph.c_str(), &error), PXS_OK);
    CHECK(error == nullptr);
    CHECK_EQ(pxs_interactions_step(runner, 1.0 / 60), PXS_OK);
    CHECK(std::abs(stage.a - 0.5) < 1e-9 && std::abs(stage.b - 1.5) < 1e-9);
    double out = 0;
    CHECK(pxs_interactions_output(runner, id, 1, &out) == 1 && std::abs(out - 0.5) < 1e-9);
    stage.track = 0.5;
    stage.runner = runner; // from the host's write, in the step: answered now, made when the step is over
    pxs_interactions_step(runner, 1.0 / 60);
    stage.runner = nullptr;
    CHECK_EQ(stage.asked.size(), std::size_t(4));
    CHECK_EQ(stage.asked[0], PXS_OK);
    CHECK_EQ(stage.asked[1], PXS_ERR_MALFORMED);
    CHECK_EQ(stage.asked[2], PXS_ERR_MALFORMED);
    CHECK_EQ(stage.asked[3], PXS_ERR_NOT_FOUND);
    CHECK(stage.added != 0);
    CHECK_EQ(pxs_interactions_remove(runner, stage.added), PXS_OK); // it joined the list
    CHECK(std::abs(stage.a - 1) < 1e-9 && std::abs(stage.b - 3) < 1e-9);

    // A key fires an action, twice for two presses in a frame; an Action sets a choice by its index and sends OSC
    CHECK_EQ(pxs_interactions_set(runner, R"({"source": "keyboard", "key": "Space", "layer": "3", "param": "go"})", &id), PXS_OK);
    pxs_interaction_event press{};
    press.source = 0;
    press.address = "Space";
    for (double v : {1.0, 0.0, 1.0, 0.0}) {
        press.value = v;
        CHECK_EQ(pxs_interactions_feed(runner, &press), PXS_OK);
    }
    pxs_interactions_step(runner, 1.0 / 60);
    CHECK_EQ(stage.fires, 2);
    CHECK_EQ(pxs_interactions_set(runner, R"({"source": "internal", "source_param": "timelines/main/tracks/dimmer/output", "mode": "action",
        "conditions": [{"op": "ge", "a": 0.6}], "if_true": [{"layer": "3", "param": "mode", "value": 2},
        {"osc_destination": "10.0.0.2:9000", "osc_address": "/cue", "osc_arguments": ["$value", 1]}]})", &id), PXS_OK);
    stage.track = 0.7;
    pxs_interactions_step(runner, 1.0 / 60);
    CHECK_EQ(stage.mode, std::string("fast"));
    CHECK(stage.osc.size() == 1 && stage.osc[0] == R"(10.0.0.2:9000 /cue ["$value",1])");
    CHECK_EQ(stage.fired, 1);
    CHECK_EQ(stage.wrongChoice, 0);

    char *levels = pxs_interactions_levels(runner);
    CHECK(levels && std::string(levels).find("\"id\":1") != std::string::npos);
    pxs_free(levels);

    // The document: saved, and all or nothing on a bad one
    char *saved = pxs_interactions_save(runner);
    CHECK(saved && std::string(saved).find("\"interaction_graph\"") != std::string::npos);
    CHECK_EQ(pxs_interactions_load(runner, R"({"interaction_graph": {"version": 2}})", &error), PXS_ERR_MALFORMED);
    CHECK(error && std::string(error).find("Interaction graph") != std::string::npos);
    pxs_free(error);
    char *same = pxs_interactions_save(runner);
    CHECK(saved && same && std::string(saved) == same);
    CHECK_EQ(pxs_interactions_load(runner, saved, nullptr), PXS_OK);
    pxs_free(same);
    pxs_free(saved);

    // Learning: on the steps' time
    CHECK_EQ(pxs_interactions_set_learning(runner, 1, -1), PXS_OK);
    CHECK_EQ(pxs_interactions_wants_midi(runner), 1);
    press.value = 1;
    pxs_interactions_feed(runner, &press);
    char *none = pxs_interactions_take_learned(runner, 0.5);
    CHECK(none && std::string(none) == "[]");
    pxs_free(none);
    pxs_interactions_step(runner, 0.6);
    char *learned = pxs_interactions_take_learned(runner, 0.5);
    CHECK(learned && std::string(learned).find("\"address\":\"Space\"") != std::string::npos);
    pxs_free(learned);

    CHECK_EQ(pxs_interactions_remove(runner, 999), PXS_ERR_NOT_FOUND);
    CHECK_EQ(pxs_interactions_set(runner, "{", nullptr), PXS_ERR_MALFORMED);
    const std::string deep = R"({"if_true": [{"osc_destination": "h:1", "osc_arguments": )" + std::string(100000, '[') + std::string(100000, ']') + "}]}";
    CHECK_EQ(pxs_interactions_set(runner, deep.c_str(), nullptr), PXS_ERR_MALFORMED);
    press.source = 9;
    CHECK_EQ(pxs_interactions_feed(runner, &press), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_interactions_step(runner, -1), PXS_ERR_ARGUMENT);
    pxs_interactions_free(runner);
}

// A callback frees the object it was called from: it is released when the call returns, and the call goes on to its end (ASan: no use after
// free; the tests run under it)
struct Reentrant {
    pxs_tree *tree = nullptr;
    pxs_interactions *runner = nullptr;
    int calls = 0;
};
int freeTheTree(void *u, const pxs_value *, size_t)
{
    auto &r = *static_cast<Reentrant *>(u);
    ++r.calls;
    pxs_tree_free(r.tree); // from inside pxs_tree_apply_packet
    return 0;                // an action answers 0 when it took the message
}
int reentrantInfo(void *, uint64_t, const char *path, pxs_interaction_info *out)
{
    if (std::string(path) != "track" && std::string(path) != "level") return 0;
    out->type = PXS_PARAM_FLOAT;
    out->max = 10;
    out->access = 3;
    out->step = 0.001;
    return 1;
}
int reentrantRead(void *, uint64_t, const char *, double *out)
{
    *out = 0.5;
    return 1;
}
int freeTheRunner(void *u, uint64_t, const char *path, const pxs_value *)
{
    auto &r = *static_cast<Reentrant *>(u);
    if (std::string(path) != "level") return 0;
    ++r.calls;
    pxs_interactions_free(r.runner); // from inside pxs_interactions_step
    return 1;
}

void freedFromACallback()
{
    Reentrant state;
    state.tree = pxs_tree_new();
    CHECK_EQ(pxs_tree_add_action(state.tree, "/go", "i", freeTheTree, &state), PXS_OK);
    const std::vector<uint8_t> packet = {'/', 'g', 'o', 0, ',', 'i', 0, 0, 0, 0, 0, 1};
    CHECK_EQ(pxs_tree_apply_packet(state.tree, packet.data(), packet.size()), 1); // the packet went to its end
    CHECK_EQ(state.calls, 1);

    pxs_interaction_host host{};
    host.size = sizeof host;
    host.user = &state;
    host.info = reentrantInfo;
    host.read = reentrantRead;
    host.write = freeTheRunner;
    state.runner = pxs_interactions_new(&host);
    CHECK(state.runner != nullptr);
    if (!state.runner) return;
    CHECK_EQ(pxs_interactions_set(state.runner, R"({"source": "internal", "source_param": "track", "holder": "0", "layer": "1", "param": "level"})", nullptr), PXS_OK);
    CHECK_EQ(pxs_interactions_step(state.runner, 1.0 / 60), PXS_OK);
    CHECK_EQ(state.calls, 2);
}

#ifdef PXS_TEST_UI
void testEveryWidget()
{
    pxs_ui *u = pxs_ui_new();
    std::vector<int> all;
    for (int kind = PXS_UI_KNOB; kind <= PXS_UI_GRADIENT; ++kind) {
        const int c = pxs_ui_add(u, kind);
        CHECK(c > 0);
        CHECK_EQ(pxs_ui_set_bounds(u, c, 0, 200. * kind, 240, 160), PXS_OK);
        all.push_back(c);
    }
    CHECK_EQ(pxs_ui_add(u, PXS_UI_GRADIENT + 1), PXS_ERR_ARGUMENT);
    // every option on every control: taken or refused, and all of them still draw and give back the values they show
    for (int option = PXS_UI_VERTICAL; option <= PXS_UI_INERTIA; ++option) {
        int taken = 0;
        for (const int c : all) taken += pxs_ui_set_option(u, c, option, 3) == PXS_OK ? 1 : 0;
        CHECK(taken > 0);
    }
    CHECK_EQ(pxs_ui_paint(u, 1)->drawing_count, all.size());
    for (const int c : all) {
        std::vector<double> v(static_cast<std::size_t>(std::max(0, pxs_ui_get_values(u, c, nullptr, 0))));
        CHECK_EQ(pxs_ui_get_values(u, c, v.data(), v.size()), static_cast<int>(v.size()));
        if (!v.empty()) CHECK_EQ(pxs_ui_set_values(u, c, v.data(), v.size()), PXS_OK);
    }
    const auto at = [&all](int kind) { return all[static_cast<std::size_t>(kind)]; };
    const double balls[]{0.1, 0.2, 0.8, 0.9};
    CHECK_EQ(pxs_ui_set_values(u, at(PXS_UI_POINTS_PAD), balls, 4), PXS_OK);
    CHECK_EQ(pxs_ui_set_ball_color(u, at(PXS_UI_POINTS_PAD), 1, 0xFFFF0000), PXS_OK);
    CHECK_EQ(pxs_ui_set_ball_color(u, at(PXS_UI_POINTS_PAD), 2, 0xFFFF0000), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_ui_set_ball_color(u, at(PXS_UI_KNOB), 0, 0xFFFF0000), PXS_ERR_ARGUMENT);
    const pxs_ui_range hertz{20, 200, 50, 0, 1, 0, 0, " Hz"};
    CHECK_EQ(pxs_ui_set_range(u, at(PXS_UI_RANGE_SLIDER), 0, &hertz), PXS_OK);
    const double both[2] = {150, 40};
    CHECK_EQ(pxs_ui_set_values(u, at(PXS_UI_RANGE_SLIDER), both, 2), PXS_OK);
    double two[2] = {0, 0};
    pxs_ui_get_values(u, at(PXS_UI_RANGE_SLIDER), two, 2);
    CHECK(two[0] == 40 && two[1] == 150);
    CHECK_EQ(pxs_ui_get_values(u, at(PXS_UI_STEP_GRID), nullptr, 0), 9); // three rows, three columns
    // a pad under a finger says which one it is
    const char *names[2] = {"Go", "Stop"};
    CHECK_EQ(pxs_ui_set_choices(u, at(PXS_UI_PADS), names, 2), PXS_OK);
    pxs_ui_event event{};
    while (pxs_ui_poll(u, &event) == 1) {}
    CHECK_EQ(pxs_ui_down(u, 230, 200. * static_cast<int>(PXS_UI_PADS) + 150, 0, PXS_UI_TOUCH, 1, 0), 1);
    int pad = -1;
    while (pxs_ui_poll(u, &event) == 1)
        if (event.kind == PXS_UI_EVENT_EDIT && event.value == 1) pad = event.index;
    CHECK_EQ(pad, 8);
    pxs_ui_cancel(u, -1);
    double rgb[3] = {0, 0, 0};
    CHECK_EQ(pxs_ui_choose_color(u, at(PXS_UI_GRADIENT), 1, 0.5, 0), 1);
    CHECK_EQ(pxs_ui_get_color(u, at(PXS_UI_GRADIENT), rgb), PXS_OK);
    CHECK(rgb[0] == 1 && rgb[1] == 0.5 && rgb[2] == 0);
    CHECK_EQ(pxs_ui_get_color(u, at(PXS_UI_KNOB), rgb), PXS_ERR_REFUSED);
    const double one[4] = {0, 1, 1, 1};
    CHECK_EQ(pxs_ui_set_values(u, at(PXS_UI_GRADIENT), one, 4), PXS_ERR_ARGUMENT);
    pxs_ui_free(u);
}

void widgets()
{
    pxs_ui *u = pxs_ui_new();
    CHECK(u != nullptr);
    const int knob = pxs_ui_add(u, PXS_UI_KNOB);
    const int menu = pxs_ui_add(u, PXS_UI_CHOICE_MENU);
    CHECK(knob > 0 && menu > knob);
    CHECK_EQ(pxs_ui_add(u, 99), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_ui_set_bounds(u, knob, 0, 0, 90, 130), PXS_OK);
    CHECK_EQ(pxs_ui_set_bounds(u, menu, 100, 0, 120, 56), PXS_OK);
    CHECK_EQ(pxs_ui_set_option(u, knob, PXS_UI_SPREAD, 1), PXS_OK);
    const pxs_ui_range range{0, 100, 50, 1, 1, 0, 0, " %"};
    CHECK_EQ(pxs_ui_set_range(u, knob, 0, &range), PXS_OK);
    const double start[2] = {50, 0.25};
    CHECK_EQ(pxs_ui_set_values(u, knob, start, 2), PXS_OK);
    char *shown = pxs_ui_text(u, knob);
    CHECK(shown && std::string(shown) == "50 %");
    pxs_free(shown);

    const pxs_ui_frame *frame = pxs_ui_paint(u, 0);
    CHECK(frame && frame->drawing_count == 2 && frame->command_count > 0 && frame->text_size > 0);
    CHECK_EQ(pxs_ui_paint(u, 0)->drawing_count, 0U); // nothing moved
    CHECK_EQ(pxs_ui_paint(u, 1)->drawing_count, 2U);

    pxs_ui_event event{};
    CHECK_EQ(pxs_ui_poll(u, &event), 0); // writing from outside says nothing
    CHECK_EQ(pxs_ui_control_at(u, 45, 40), knob);
    CHECK_EQ(pxs_ui_down(u, 45, 40, 0, PXS_UI_MOUSE, 0, 0), 1);
    CHECK_EQ(pxs_ui_move(u, 45, 10, 0, 0), 1);
    CHECK_EQ(pxs_ui_up(u, 45, 10, 1, 0, 0), 1);
    std::vector<int> phases;
    while (pxs_ui_poll(u, &event) == 1)
        if (event.kind == PXS_UI_EVENT_EDIT && event.control == static_cast<uint32_t>(knob)) phases.push_back(event.value);
    CHECK(phases.size() >= 3 && phases.front() == 0 && phases.back() == 2);
    double now[2] = {0, 0};
    CHECK_EQ(pxs_ui_get_values(u, knob, now, 2), 2);
    CHECK(now[0] > 50 && now[1] == 0.25);
    CHECK_EQ(pxs_ui_paint(u, 0)->drawing_count, 1U);

    // a right click: back to the default, as one edit; nothing while the control is held, or where there is none
    CHECK_EQ(pxs_ui_down(u, 45, 40, 1.4, PXS_UI_MOUSE, 0, 0), 1);
    CHECK_EQ(pxs_ui_secondary(u, 45, 40), 0);
    CHECK_EQ(pxs_ui_cancel(u, 0), PXS_OK);
    while (pxs_ui_poll(u, &event) == 1) {}
    CHECK_EQ(pxs_ui_secondary(u, 45, 40), 1);
    CHECK_EQ(pxs_ui_get_values(u, knob, now, 1), 2);
    CHECK(now[0] == 50);
    phases.clear();
    while (pxs_ui_poll(u, &event) == 1)
        if (event.kind == PXS_UI_EVENT_EDIT && event.control == static_cast<uint32_t>(knob)) phases.push_back(event.value);
    CHECK((phases == std::vector<int>{0, 1, 2})); // as a drag says it
    CHECK_EQ(pxs_ui_paint(u, 0)->drawing_count, 1U);
    CHECK_EQ(pxs_ui_secondary(u, 95, 40), 0);
    CHECK_EQ(pxs_ui_secondary(u, NAN, 40), PXS_ERR_ARGUMENT);
    CHECK_EQ(pxs_ui_secondary(nullptr, 45, 40), PXS_ERR_ARGUMENT);

    const char *const choices[2] = {"Time", "Ratio"};
    CHECK_EQ(pxs_ui_set_choices(u, menu, choices, 2), PXS_OK);
    CHECK_EQ(pxs_ui_choose(u, menu, 1), 1);
    CHECK_EQ(pxs_ui_get_values(u, menu, now, 1), 1);
    CHECK(now[0] == 1);

    // removed while held: its gesture and its events go with it
    CHECK_EQ(pxs_ui_down(u, 45, 40, 2, PXS_UI_MOUSE, 0, 0), 1);
    CHECK_EQ(pxs_ui_remove(u, knob), PXS_OK);
    CHECK_EQ(pxs_ui_move(u, 45, 10, 0, 0), 0);
    CHECK_EQ(pxs_ui_remove(u, knob), PXS_ERR_NOT_FOUND);
    while (pxs_ui_poll(u, &event) == 1) CHECK(event.control != static_cast<uint32_t>(knob));

    const int curve = pxs_ui_add(u, PXS_UI_CURVE);
    const pxs_ui_key keys[2] = {{0, 0, 0, 0, 0, 0, 0}, {1, 0.5, 0, 0, 0, 0, 0}};
    CHECK_EQ(pxs_ui_set_keys(u, curve, keys, 2), PXS_OK);
    pxs_ui_key back[2]{};
    CHECK_EQ(pxs_ui_get_keys(u, curve, back, 2), 2);
    CHECK(back[1].v == 0.5);

    pxs_ui_theme theme{};
    CHECK_EQ(pxs_ui_theme_preset(1, &theme), PXS_OK);
    CHECK_EQ(pxs_ui_set_theme(u, &theme), PXS_OK);
    CHECK(pxs_ui_paint(u, 0)->drawing_count > 0);
    pxs_ui_free(u);
    pxs_ui_free(nullptr);
}
#else
void widgets() {}
#endif

// The controls page: the application moves the bytes and does what a client asks
void controlsPage()
{
    const auto own = [](char *p) {
        std::string s = p ? p : "";
        pxs_free(p);
        return s;
    };
    const std::string read = own(pxs_control_read(R"({"id":"4","kind":"slider","min":5,"max":1,"name":"Dim","other":1})"));
    CHECK(read.find("\"max\":6.0") != std::string::npos && read.find("other") == std::string::npos);
    CHECK(pxs_control_read("[]") == nullptr && pxs_control_read("{") == nullptr && pxs_control_read(nullptr) == nullptr);
    CHECK(own(pxs_control_edit(read.c_str(), R"({"name":"Fog","curve":99})")).find("\"curve\":10.0") != std::string::npos);
    CHECK(pxs_control_edit(read.c_str(), "3") == nullptr);
    CHECK(own(pxs_control_edit(R"({"id":"5","kind":"multi","count":2,"values":[0.5,0.25]})", R"({"count":3,"default":0.75})"))
              .find("[0.5,0.25,0.75]") != std::string::npos);
    CHECK(own(pxs_controls_tidy(R"([{"id":"1","kind":"slider","group":"9"}])")).find("group") == std::string::npos);
    CHECK(own(pxs_control_filter_catalog()).find("\"filters\"") != std::string::npos);
    pxs_physics p;
    pxs_physics_defaults(&p);
    p.mode = 2;
    pxs_physics_homing(&p);
    CHECK(p.tension > 0);

    pxs_control_hub *hub = pxs_control_hub_new();
    CHECK(pxs_control_hub_set_pin(hub, "no") == PXS_ERR_REFUSED && pxs_control_hub_set_pin(hub, "") == PXS_OK);
    CHECK(pxs_control_hub_set_front_page(hub, "<p>front</p>", "default-src 'none'") == PXS_OK);
    CHECK(pxs_control_hub_set_options(hub, R"({"name":"Desk","maxFrame":100000,"sharedPage":true})") == PXS_OK);
    CHECK(pxs_control_hub_set_options(hub, "[") == PXS_ERR_MALFORMED);
    CHECK(pxs_control_hub_set_controls(hub, R"([{"id":"1","kind":"slider"},{"id":"1","kind":"slider"}])") == PXS_ERR_ARGUMENT);
    CHECK(pxs_control_hub_set_controls(hub, R"([{"id":"1","kind":"slider","reset":true},{"id":"2","kind":"text"},
        {"id":"3","kind":"slider","targets":[{"scope":"8","path":"/a","label":"Desk:/a"}]}])") == PXS_OK);
    const double half = 0.5, wild = std::nan("");
    CHECK(pxs_control_hub_set_numbers(hub, 1, &half, 1) == PXS_OK && pxs_control_hub_set_numbers(hub, 9, &half, 1) == PXS_ERR_NOT_FOUND);
    CHECK(pxs_control_hub_set_numbers(hub, 1, &wild, 1) == PXS_ERR_ARGUMENT);

    bool closed = false;
    const auto drain = [&] {
        std::string all;
        pxs_control_hub_out o;
        while (pxs_control_hub_drain(hub, &o) == 1) {
            all.append(reinterpret_cast<const char *>(o.data), o.size);
            closed |= o.close != 0;
        }
        return all;
    };
    const auto say = [&](uint64_t id, const std::string &bytes) {
        return pxs_control_hub_receive(hub, id, reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size(), 0);
    };
    const uint64_t get = pxs_control_hub_open(hub, "10.0.0.1", 0);
    CHECK(say(get, "GET / HTTP/1.1\r\nHost: 10.0.0.9\r\n\r\n") == PXS_OK && drain().find("<p>front</p>") != std::string::npos && closed);
    pxs_control_hub_closed(hub, get);
    const uint64_t id = pxs_control_hub_open(hub, "10.0.0.1", 0);
    say(id, "GET /ws HTTP/1.1\r\nHost: 10.0.0.9\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
    const std::string first = drain();
    CHECK(first.find("\"title\":\"Desk\"") != std::string::npos && first.find("\"reset\":true") != std::string::npos);
    CHECK(first.find("\"value\":0.5") != std::string::npos && first.find("Desk:/a") != std::string::npos &&
          pxs_control_hub_clients(hub) == 1);
    const auto frame = [](const std::string &json) {
        const auto b = pxs::core::websocket::encodeMasked(1, std::vector<uint8_t>(json.begin(), json.end()), 7);
        return std::string(b.begin(), b.end());
    };
    say(id, frame(R"({"t":"set","id":"1","v":0.75})") + frame(R"({"t":"watch","id":"1"})"));
    uint64_t who = 0;
    CHECK(own(pxs_control_hub_message(hub, &who)) == R"({"t":"set","id":"1","v":0.75})" && who == id);
    CHECK(own(pxs_control_hub_message(hub, &who)) == R"({"t":"watch","id":"1"})" && pxs_control_hub_message(hub, &who) == nullptr);
    const double stage = 0.25, now = 0.75;
    pxs_control_hub_set_trace(hub, 1, 0.75, &stage, 1);
    pxs_control_hub_set_numbers(hub, 1, &now, 1);
    pxs_control_hub_set_text(hub, 2, "Hello");
    pxs_control_hub_tick(hub, 50);
    const std::string then = drain();
    CHECK(then.find("\"1\":0.75") != std::string::npos && then.find("\"2\":\"Hello\"") != std::string::npos &&
          then.find("\"stages\"") != std::string::npos);
    pxs_control_hub_leave_controls(hub, id);
    pxs_control_hub_set_controls(hub, "[]");
    pxs_control_hub_tick(hub, 100);
    CHECK(drain().empty());
    pxs_control_hub_send(hub, id, "{}");
    CHECK(drain().size() == 4);
    say(id, frame("{}"));
    pxs_control_hub_closed(hub, id); // what it asked and nobody took goes with it
    CHECK(pxs_control_hub_message(hub, &who) == nullptr && pxs_control_hub_clients(hub) == 0);
    pxs_control_hub_reset(hub);
    pxs_control_hub_free(hub);
    pxs_control_hub_free(nullptr);
}

} // namespace

int main()
{
    controlsPage();
    widgets();
    testEveryWidget();
    freedFromACallback();
    general();
    oscRoundTrip();
    theAddressSpace();
    aNodeOfSeveralArguments();
    theOtherSide();
    writesToADevice();
    dmx();
    midi();
    websocket();
    filters();
    physics();
    interactions();
    return pxs_test::finish("c_api");
}
