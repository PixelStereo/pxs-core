#pragma once
// What the tests of the applications share: they run on this machine alone, on free ports, and a client looks at them as any other would.
#include <pxs/core/app/app.h>
#include <pxs/core/net/client.h>
#include <pxs/core/net/udp.h>

#include "check.h"

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pxs_test {

inline constexpr int kPatienceMs = 5000; // never slept: how long before something that does not come is a failure

inline pxs::core::app::Options local()
{
    pxs::core::app::Options options;
    options.localOnly = true;
    return options;
}

inline bool near(double a, double b, double e = 1e-6)
{
    return std::fabs(a - b) <= e;
}

// An OSCQuery client of that application, on its loop, its tree read
class Client {
public:
    explicit Client(pxs::core::app::App &app) : m_app(app), m_client(app.loop())
    {
        bool ready = false;
        m_client.ready = [&] { ready = true; };
        m_client.open("127.0.0.1", app.httpPort());
        CHECK(until([&] { return ready; }));
        m_client.ready = nullptr;
    }
    bool until(const std::function<bool()> &done) { return m_app.loop().runUntil(done, kPatienceMs); }
    void listen(const std::string &path) { m_client.listen(path); }
    bool write(const std::string &path, const pxs::core::ValueList &values = {}) { return m_client.write(path, values); }
    bool has(const std::string &path) const { return m_client.tree().find(path) != nullptr; }
    pxs::core::Value value(const std::string &path) const
    {
        const auto *node = m_client.tree().find(path);
        return node && !node->value.empty() ? node->value.front() : pxs::core::Value();
    }

private:
    pxs::core::app::App &m_app;
    pxs::core::net::OscQueryClient m_client;
};

// Sends OSC to an application as a remote control does: a datagram, no session
class Remote {
public:
    explicit Remote(pxs::core::app::App &app) : m_app(app), m_socket(app.loop()) { CHECK(m_socket.open({})); }
    void send(const std::string &address, const std::string &types, std::vector<pxs::core::osc::Value> args)
    {
        CHECK(
            m_socket.send(pxs::core::osc::encode(pxs::core::osc::Message{address, types, std::move(args)}), {0x7F000001, m_app.oscPort()}));
    }

private:
    pxs::core::app::App &m_app;
    pxs::core::net::UdpSocket m_socket;
};

} // namespace pxs_test
