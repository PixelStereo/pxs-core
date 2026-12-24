// Inside the C interface only: what its files share (the handles, the guard, the value conversions).
#pragma once

#include <pxs/c/pxs.h>

#include <pxs/core/dmx/frame.h>
#include <pxs/core/filter/filter.h>
#include <pxs/core/interaction/runner.h>
#include <pxs/core/midi/message.h>
#include <pxs/core/osc/codec.h>
#include <pxs/core/oscquery/answer.h>
#include <pxs/core/oscquery/remote.h>
#include <pxs/core/physics/physics.h>
#include <pxs/core/tree/model.h>
#include <pxs/core/tree/osc_bridge.h>
#include <pxs/core/tree/preset.h>
#include <pxs/core/version.h>
#include <pxs/core/websocket/frame.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace core = pxs::core;
namespace tree = pxs::core::tree;
namespace oscquery = pxs::core::oscquery;

// No exception crosses the boundary: every entry point runs its body here.
#define PXS_TRY(failure, ...)           \
    try {                               \
        __VA_ARGS__                     \
    } catch (...) {                     \
        return failure;                 \
    }

struct pxs_osc_packet {
    std::vector<core::osc::Message> messages;
};

struct pxs_remote {
    oscquery::RemoteTree tree;
};

struct pxs_filter_chain {
    pxs::core::filter::Chain chain;
    std::vector<pxs::core::filter::StageView> views;
    std::vector<std::vector<pxs::core::timeline::Key>> curves; // the stages' keys, as pxs-core has them
};

namespace capi {

// How a handle outlives the callbacks it makes: a free asked from inside a call (from a setter, an action, the host) waits for the
// outermost call to return, so that the function that is running does not go on with an object that is gone.
struct Lifetime {
    int calls = 0;
    bool freed = false;
};

// Every entry point that gets a handle holds one of these for its whole run.
template <class Handle> class Call {
public:
    explicit Call(const Handle *h) : m_handle(const_cast<Handle *>(h))
    {
        if (m_handle) ++m_handle->life.calls;
    }
    Call(const Call &) = delete;
    Call &operator=(const Call &) = delete;
    ~Call()
    {
        if (m_handle && --m_handle->life.calls == 0 && m_handle->life.freed) delete m_handle;
    }

private:
    Handle *m_handle;
};

// pxs_<name>_free
template <class Handle> void release(Handle *h)
{
    if (!h) return;
    if (h->life.calls > 0) h->life.freed = true;
    else delete h;
}

} // namespace capi

struct pxs_tree {
    tree::Tree tree;
    pxs_output_fn output = nullptr;
    void *outputUser = nullptr;
    capi::Lifetime life;
};

namespace capi {

inline core::Value fromC(const pxs_value &v)
{
    switch (v.kind) {
    case PXS_BOOL: return core::Value(v.boolean != 0);
    case PXS_INT32: return core::Value(static_cast<std::int32_t>(v.integer));
    case PXS_INT64: return core::Value(static_cast<std::int64_t>(v.integer));
    case PXS_FLOAT: return core::Value(static_cast<float>(v.number));
    case PXS_DOUBLE: return core::Value(v.number);
    case PXS_STRING: return core::Value(v.data ? std::string(reinterpret_cast<const char *>(v.data), v.size) : std::string());
    case PXS_VEC2: return core::Value(core::Vec2{v.vec[0], v.vec[1]});
    case PXS_VEC3: return core::Value(core::Vec3{v.vec[0], v.vec[1], v.vec[2]});
    case PXS_VEC4: return core::Value(core::Vec4{v.vec[0], v.vec[1], v.vec[2], v.vec[3]});
    case PXS_BLOB: return core::Value(core::Blob(v.data, v.data ? v.data + v.size : v.data));
    default: return core::Value();
    }
}

// `v` points into `value`, which must outlive it
inline void toC(const core::Value &value, pxs_value &v)
{
    std::memset(&v, 0, sizeof v);
    using K = core::Value::Kind;
    switch (value.kind()) {
    case K::Nothing: v.kind = PXS_NIL; break;
    case K::Boolean: v.kind = PXS_BOOL; v.boolean = *value.get<bool>() ? 1 : 0; break;
    case K::Integer32: v.kind = PXS_INT32; v.integer = *value.get<std::int32_t>(); break;
    case K::Integer64: v.kind = PXS_INT64; v.integer = *value.get<std::int64_t>(); break;
    case K::Float: v.kind = PXS_FLOAT; v.number = double(*value.get<float>()); break;
    case K::Double: v.kind = PXS_DOUBLE; v.number = *value.get<double>(); break;
    case K::String: {
        const std::string &s = *value.get<std::string>();
        v.kind = PXS_STRING;
        v.data = reinterpret_cast<const std::uint8_t *>(s.c_str());
        v.size = s.size();
        break;
    }
    case K::Vector2: v.kind = PXS_VEC2; for (std::size_t i = 0; i < 2; ++i) v.vec[i] = (*value.get<core::Vec2>())[i]; break;
    case K::Vector3: v.kind = PXS_VEC3; for (std::size_t i = 0; i < 3; ++i) v.vec[i] = (*value.get<core::Vec3>())[i]; break;
    case K::Vector4: v.kind = PXS_VEC4; for (std::size_t i = 0; i < 4; ++i) v.vec[i] = (*value.get<core::Vec4>())[i]; break;
    case K::Bytes: {
        const core::Blob &b = *value.get<core::Blob>();
        v.kind = PXS_BLOB;
        v.data = b.data();
        v.size = b.size();
        break;
    }
    }
}

inline std::uint8_t *duplicate(const std::vector<std::uint8_t> &bytes)
{
    auto *p = static_cast<std::uint8_t *>(std::malloc(bytes.empty() ? 1 : bytes.size()));
    if (p && !bytes.empty()) std::memcpy(p, bytes.data(), bytes.size());
    return p;
}

inline char *duplicate(const std::string &s)
{
    char *p = static_cast<char *>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

inline std::string text(const char *s) { return s ? std::string(s) : std::string(); }

// An address a node can be declared at: absolute, and with a name (the root is not one to declare: Tree::add("/") answers it)
inline bool declarable(const char *path) { return path && path[0] == '/' && std::string_view(path).find_first_not_of('/') != std::string_view::npos; }

} // namespace capi

using capi::fromC;
using capi::toC;
using capi::duplicate;
using capi::text;
using capi::declarable;
