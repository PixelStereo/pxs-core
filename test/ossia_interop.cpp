// Optional integration with the official ossia-cpp SDK. Use an isolated runner.
#include <ossia-cpp/ossia-cpp98.hpp>
#include <pxs/core/net/client.h>
#include <pxs/core/net/server.h>
#include <pxs/core/tree/bind.h>
#include <chrono>
#include <cstdio>
#include <future>
#include <stdexcept>

using namespace pxs::core;
using namespace std::chrono_literals;

#define REQUIRE(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

static void pxsClient()
{
    opp::oscquery_server server("OssiaFixture", 38761, 38762);
    auto root = server.get_root_node();
    auto gain = root.create_float("gain");
    gain.set_min(0.f).set_max(1.f).set_unit("distance.m").set_description("Distance");
    gain.set_value_step_size(0.125).set_value(0.25f);
    auto xy = root.create_vec2f("point");
    xy.set_value(opp::value::vec2f{{0.25f, 0.75f}});
    net::Loop loop;
    net::OscQueryClient client(loop);
    client.failed = [](const auto &error) { std::fprintf(stderr, "%s\n", error.c_str()); };
    for (int i = 0; i < 2; ++i) {
        client.open("127.0.0.1", 38762);
        REQUIRE(loop.runUntil([&] { return client.state() == net::OscQueryClient::State::Ready; }, 5000));
        const auto *n = client.tree().find("/gain");
        const auto *point = client.tree().find("/point");
        REQUIRE(n && point);
        std::fprintf(stderr, "%s\n%s\n", oscquery::remoteNodeJson(client.tree(), "/gain").c_str(),
                     oscquery::remoteNodeJson(client.tree(), "/point").c_str());
        tree::ParamInfo info;
        REQUIRE(n->toParamInfo(&info) && !info.unbounded && info.min == 0 && info.max == 1);
        REQUIRE(n->step == 0.125 && n->description == "Distance");
        REQUIRE(!n->unit.empty() && n->unit.front() == "distance.m");
        REQUIRE(point->value.size() == 2 && point->value[1].number() == (i ? -50.0 : 0.75));
        const float target = i == 0 ? 0.5f : 0.75f;
        REQUIRE(client.write("/gain", {target}));
        REQUIRE(loop.runUntil([&] { return gain.get_value().to_float() == target; }, 3000));
        REQUIRE(client.write("/point", {Vec2{target * 200, -target * 100}}));
        REQUIRE(loop.runUntil([&] {
            auto pos = xy.get_value().to_vec2f();
            return pos[0] == target * 200 && pos[1] == -target * 100;
        }, 3000));
        root.create_float("added").set_value(target);
        client.refresh();
        REQUIRE(loop.runUntil([&] { return client.tree().find("/added"); }, 3000));
        root.remove_child("added");
        client.refresh();
        REQUIRE(loop.runUntil([&] { return !client.tree().find("/added"); }, 3000));
        client.close();
    }
}

static void ossiaClient()
{
    net::Loop loop;
    tree::Tree t;
    float value = 0.25f;
    auto &gain = t.add("/gain");
    gain.type = "f";
    gain.access = 3;
    gain.description = "Distance";
    gain.unit = {"distance.m"};
    gain.range = {tree::ArgRange{0.f, 1.f, {}, {}}};
    gain.step = 0.125;
    gain.get = [&] { return ValueList{value}; };
    gain.set = [&](const ValueList &v) {
        if (v.size() != 1 || !v.front().number()) return false;
        value = float(*v.front().number());
        return true;
    };
    struct Cursor {
        Vec2 point{0.25f, 0.75f};
        static void describe(tree::Builder<Cursor> &b) { b.field("point", &Cursor::point); }
    } cursor;
    auto binding = tree::bind(t, "/cursor", cursor);
    REQUIRE(binding);
    net::OscService server(loop, t, "PxsFixture");
    net::ServiceOptions options;
    options.localOnly = true;
    REQUIRE(server.start(options));
    for (float target : {0.5f, 0.75f}) {
        auto mirror = std::async(std::launch::async, [port = server.httpPort(), target] {
            opp::oscquery_mirror peer("PxsFixture", "ws://127.0.0.1:" + std::to_string(port));
            peer.refresh();
            auto root = peer.get_root_node();
            auto remote = root.find_child("gain");
            REQUIRE(remote);
            REQUIRE(remote.get_description() == "Distance");
            REQUIRE(remote.get_unit() == "distance.m");
            REQUIRE(remote.get_min().to_float() == 0 && remote.get_max().to_float() == 1);
            REQUIRE(remote.get_value_step_size() == 0.125);
            auto pair = root.find_child("cursor").find_child("point");
            REQUIRE(pair && pair.get_value().is_vec2f());
            REQUIRE(pair.get_value().to_vec2f()[1] == (target == 0.5f ? 0.75f : -50.f));
            pair.set_value(opp::value::vec2f{{target * 200, -target * 100}});
            remote.set_value(target);
        });
        REQUIRE(loop.runUntil([&] { return mirror.wait_for(0ms) == std::future_status::ready; }, 15000));
        mirror.get();
        REQUIRE(loop.runUntil([&] { return value == target && cursor.point[0] == target * 200 && cursor.point[1] == -target * 100; }, 3000));
    }
}

int main()
{
    int failures = 0;
    for (auto test : {pxsClient, ossiaClient}) {
        const char *name = test == pxsClient ? "pxs client" : "ossia client";
        try {
            test();
            std::fprintf(stderr, "%s OK\n", name);
        } catch (const std::exception &error) {
            std::fprintf(stderr, "%s failed: %s\n", name, error.what());
            ++failures;
        }
    }
    return failures;
}
