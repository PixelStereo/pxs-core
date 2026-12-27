#pragma once
// A client of one OSCQuery device: reads its description (HOST_INFO, then the tree), follows the values it is asked to (LISTEN
// over its WebSocket, opened again when it closes; on a device that does not push, and meanwhile, they are asked for a few times a second)
// and writes to it over OSC. A value that does not come is left alone and asked for again later: only a device that does not say who it is,
// or what it holds, any more is failed().
#include <pxs/core/net/loop.h>
#include <pxs/core/oscquery/client.h>

#include <functional>
#include <memory>
#include <string>

namespace pxs::core::net {

class OscQueryClient {
public:
    enum class State { Idle, Connecting, Ready, Failed };

    explicit OscQueryClient(Loop &loop);
    ~OscQueryClient();

    void open(const std::string &host, std::uint16_t httpPort); // a name or an address; the tree arrives with ready()
    void close();
    State state() const;
    const oscquery::RemoteTree &tree() const;
    std::string name() const; // HOST_INFO NAME
    std::uint16_t oscPort() const;
    bool pushes() const;      // the device sends the values it is asked to listen to (else they are polled)

    void listen(const std::string &path); // valueChanged() says each change
    void ignore(const std::string &path);
    bool write(const std::string &path, const ValueList &values); // false: no such node, not writable, or not ready
    void refresh();                                               // the tree again

    std::function<void()> ready, treeChanged;
    std::function<void(const std::string &path, const ValueList &value)> valueChanged;
    std::function<void(const std::string &reason)> failed;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace pxs::core::net
