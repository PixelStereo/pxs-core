#pragma once
// An OSCQuery client without its sockets: what HOST_INFO says, the OSC message of a write and the values of a message received,
// the commands of the WebSocket, when to ask again, and reading an HTTP answer. The tree a device describes is
// core::RemoteTree. The transport is the application's: pxs-core::net or a toolkit's.
#include <pxs/core/osc/codec.h>
#include <pxs/core/oscquery/remote.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::oscquery {

constexpr std::size_t kMaxListened = 256;
constexpr std::size_t kMaxReply = 8 << 20;
constexpr int kPollMs = 250;

struct HostInfo {
    std::string name;
    int oscPort = 0;     // OSC_PORT, else the HTTP port (the OSCQuery proposal says so); 0: the device takes no OSC
    bool listen = false; // EXTENSIONS LISTEN: it can push values over its WebSocket
    int wsPort = 0;      // WS_PORT, else the HTTP port
};
std::optional<HostInfo> parseHostInfo(std::string_view json, int httpPort); // nothing: not a JSON object

// {"COMMAND": "LISTEN", "DATA": "/path"}
std::string commandJson(std::string_view command, std::string_view path);
// A server's text message that says the address space changed (PATH_ADDED, PATH_REMOVED, PATH_RENAMED, PATH_CHANGED)
bool saysTreeChanged(std::string_view json);

// A momentary action (a writable node with an N or I tag, or with no TYPE and nothing under it) is written without arguments
bool isMomentaryAction(const RemoteNode &node);
// The arguments of a node as an OSC message of its type tags, one value per tag (an array's brackets have a place each)
osc::Message toMessage(const RemoteNode &node, const ValueList &values);
// The values of a message: one per tag, the brackets of an array left out
ValueList fromMessage(const osc::Message &message);

struct Write {
    osc::Message message;
    ValueList told;      // what the node holds now, as far as the client knows (a device that pushes will confirm)
    bool action = false; // nothing is held
};
// Nothing: the node cannot be written, or the number of values does not fit (an array's brackets may be left out)
std::optional<Write> planWrite(const RemoteNode &node, const ValueList &values);

// What is followed, and when to ask the device again: a call every kPollMs
class Follow {
public:
    struct Tick {
        bool refresh = false;           // the whole tree (the device's own changes: a layer added), every three seconds
        std::vector<std::string> values; // the addresses to ask ?VALUE of
    };
    bool listen(const std::string &path); // false: already, or too many
    bool ignore(const std::string &path) { return m_listening.erase(path) > 0; }
    const std::set<std::string> &listening() const { return m_listening; }
    // A device that pushes is asked once a second all the same: what it did not push, or a push that did not reach us, is found
    Tick tick(bool pushes);
    void clear();

private:
    std::set<std::string> m_listening;
    unsigned m_ticks = 0, m_slow = 0;
};

// Reads an HTTP answer as it arrives (Content-Length, chunked, or ended by the connection's end)
class HttpResponse {
public:
    enum class State { Reading, Done, Failed };
    State add(const std::uint8_t *data, std::size_t size);
    State end(); // the connection closed
    State state() const { return m_state; }
    int status() const { return m_status; }
    const std::string &body() const { return m_body; }
    // The value of a header, by its lower-case name
    std::string header(const std::string &name) const;
    // What came after the headers of a 101 (the first WebSocket frames)
    const std::string &rest() const { return m_raw; }

private:
    State parse(bool closed);
    std::string m_raw, m_body;
    std::string m_chunks;       // the chunks decoded so far (m_raw is read up to m_chunkAt)
    std::size_t m_chunkAt = 0;
    std::map<std::string, std::string> m_headers;
    int m_status = 0;
    bool m_headed = false;
    State m_state = State::Reading;
};

} // namespace pxs::core::oscquery
