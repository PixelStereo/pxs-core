#include "internal.h"

#include "../json_bounded.h"

#include <pxs/core/oscquery/client.h>

#include <nlohmann/json.hpp>

namespace {

int writePacket(const oscquery::RemoteNode &node, const char *valuesJson, std::uint8_t **out, std::size_t *size)
{
    const auto values = oscquery::valuesFromJson(valuesJson);
    if (!values) return PXS_ERR_MALFORMED;
    const auto write = oscquery::planWrite(node, *values);
    if (!write) return PXS_ERR_REFUSED;
    const core::osc::Bytes bytes = core::osc::encode(write->message);
    *out = duplicate(bytes);
    if (!*out) return PXS_ERR_INTERNAL;
    *size = bytes.size();
    return PXS_OK;
}

} // namespace

extern "C" {

// ---- the address space ----

pxs_tree *pxs_tree_new(void)
{
    try {
        return new pxs_tree;
    } catch (...) {
        return nullptr;
    }
}

void pxs_tree_free(pxs_tree *t) { capi::release(t); }

int pxs_tree_add_parameter(pxs_tree *t, const char *path, const char *label, int type, double min, double max, const char *const *choices,
                           std::size_t choice_count, pxs_get_fn get, pxs_set_fn set, void *user)
{
    const capi::Call call(t);
    if (!t || !declarable(path) || type < PXS_PARAM_FLOAT || type > PXS_PARAM_TRIGGER) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const std::string where = path;
        const auto slash = where.find_last_of('/');
        const std::string leaf = slash == std::string::npos ? where : where.substr(slash + 1);
        auto p = std::make_unique<tree::Parameter>(leaf, label ? label : leaf, static_cast<tree::ParamInfo::Type>(type));
        if (type == PXS_PARAM_FLOAT || type == PXS_PARAM_INT) p->range(min, max);
        if (type == PXS_PARAM_CHOICE) {
            std::vector<std::string> keys;
            for (std::size_t i = 0; choices && i < choice_count; ++i) keys.push_back(text(choices[i]));
            p->choices(keys);
        }
        if (!get) p->writeOnly();
        else if (!set) p->readOnly();
        if (type != PXS_PARAM_TRIGGER) {
            p->bind(
                [get, user]() -> core::Value {
                    if (!get) return {};
                    pxs_value v;
                    std::memset(&v, 0, sizeof v);
                    if (get(user, &v) != 0) return {};
                    return fromC(v);
                },
                [set, user](const core::Value &value) {
                    if (!set) return;
                    pxs_value v;
                    toC(value, v);
                    set(user, &v);
                });
        } else {
            p->bind(nullptr, [set, user](const core::Value &) {
                if (!set) return;
                pxs_value v;
                std::memset(&v, 0, sizeof v);
                set(user, &v);
            });
        }
        t->tree.add(where, std::move(p));
        return PXS_OK;
    })
}

int pxs_tree_add_node(pxs_tree *t, const pxs_node *spec)
{
    const capi::Call call(t);
    if (!t || !spec || !declarable(spec->path) || !spec->types || (spec->access & ~3)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const std::string type = spec->types;
        std::size_t arguments = 0;
        for (char c : type)
            if (c != '[' && c != ']') ++arguments;
        const auto update = t->tree.beginUpdate();
        tree::Node &n = t->tree.declare(spec->path);
        n.type = type;
        n.access = spec->access;
        n.description = text(spec->description);
        if (spec->unit) n.unit.assign(std::max<std::size_t>(1, arguments), text(spec->unit));
        for (std::size_t i = 0; spec->min && spec->max && i < spec->range_count; ++i) {
            tree::ArgRange r;
            r.min = core::Value(spec->min[i]);
            r.max = core::Value(spec->max[i]);
            n.range.push_back(r);
        }
        if (spec->vals && spec->vals_count) {
            tree::ArgRange r;
            for (std::size_t i = 0; i < spec->vals_count; ++i) r.vals.emplace_back(text(spec->vals[i]));
            n.range.push_back(r);
        }
        if (!n.range.empty() && spec->min) n.clip = "both";
        if (spec->defaults && spec->defaults_count) {
            core::ValueList d;
            for (std::size_t i = 0; i < spec->defaults_count; ++i) d.push_back(fromC(spec->defaults[i]));
            n.defaultValue = [d] { return d; };
        }
        const pxs_values_get_fn get = spec->get;
        const pxs_values_set_fn set = spec->set;
        void *const user = spec->user;
        const std::size_t capacity = std::max<std::size_t>(1, arguments);
        if (get && (spec->access & 1)) {
            n.get = [get, user, capacity]() -> core::ValueList {
                std::vector<pxs_value> buf(capacity);
                for (pxs_value &v : buf) std::memset(&v, 0, sizeof v);
                std::size_t count = 0;
                if (get(user, buf.data(), capacity, &count) != 0) return {};
                core::ValueList out;
                for (std::size_t i = 0; i < count && i < capacity; ++i) out.push_back(fromC(buf[i]));
                return out;
            };
        }
        if (set && (spec->access & 2)) {
            n.set = [set, user](const core::ValueList &values) {
                std::vector<pxs_value> buf(values.size());
                for (std::size_t i = 0; i < values.size(); ++i) toC(values[i], buf[i]);
                return set(user, buf.empty() ? nullptr : buf.data(), buf.size()) == 0;
            };
        }
        return PXS_OK;
    })
}

int pxs_tree_add_action(pxs_tree *t, const char *path, const char *types, pxs_action_fn action, void *user)
{
    const capi::Call call(t);
    if (!t || !declarable(path) || !action) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        t->tree.addAction(path, text(types), [action, user](const core::ValueList &args) {
            std::vector<pxs_value> values(args.size());
            for (std::size_t i = 0; i < args.size(); ++i) toC(args[i], values[i]);
            return action(user, values.empty() ? nullptr : values.data(), values.size()) == 0;
        });
        return PXS_OK;
    })
}

int pxs_tree_add_signal(pxs_tree *t, const char *path, const char *types)
{
    const capi::Call call(t);
    if (!t || !declarable(path)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        t->tree.addSignal(path, text(types));
        return PXS_OK;
    })
}

int pxs_tree_remove(pxs_tree *t, const char *path)
{
    const capi::Call call(t);
    if (!t || !path) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return t->tree.remove(path) ? PXS_OK : PXS_ERR_NOT_FOUND; })
}

void pxs_tree_set_output(pxs_tree *t, pxs_output_fn output, void *user)
{
    const capi::Call call(t);
    if (!t) return;
    try {
        t->output = output;
        t->outputUser = user;
        if (!output) {
            t->tree.setOutput(nullptr);
            return;
        }
        pxs_tree *self = t;
        t->tree.setOutput([self](const core::osc::Message &m) {
            if (!self->output) return;
            const core::osc::Bytes bytes = core::osc::encode(m);
            self->output(self->outputUser, bytes.data(), bytes.size());
        });
    } catch (...) { // NOLINT(bugprone-empty-catch): nothing crosses the C interface; the output stays as it was
    }
}

int pxs_tree_apply_packet(pxs_tree *t, const std::uint8_t *data, std::size_t size)
{
    const capi::Call call(t);
    if (!t || !data || size == 0) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        std::vector<core::osc::Message> messages;
        if (!core::osc::decode(data, size, messages)) return PXS_ERR_MALFORMED;
        int accepted = 0;
        for (const core::osc::Message &m : messages) accepted += t->tree.apply(m);
        return accepted;
    })
}

int pxs_tree_changed(pxs_tree *t, const char *path)
{
    const capi::Call call(t);
    if (!t || !path) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return t->tree.changed(path) ? PXS_OK : PXS_ERR_NOT_FOUND; })
}

int pxs_tree_fire(pxs_tree *t, const char *path, const pxs_value *args, std::size_t argc)
{
    const capi::Call call(t);
    if (!t || !path || (argc && !args)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        core::ValueList values;
        for (std::size_t i = 0; i < argc; ++i) values.push_back(fromC(args[i]));
        return t->tree.fire(path, values) ? PXS_OK : PXS_ERR_NOT_FOUND;
    })
}

int pxs_tree_lock(pxs_tree *t, const char *path, int locked)
{
    const capi::Call call(t);
    if (!t || !path) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return t->tree.setLocked(path, locked != 0) ? PXS_OK : PXS_ERR_NOT_FOUND; })
}

char *pxs_oscquery_answer(const pxs_tree *t, const char *name, int osc_port, const char *method, const char *target, int *status)
{
    const capi::Call call(t);
    if (status) *status = 0;
    if (!t || !method || !target) {
        if (status) *status = 400;
        return nullptr;
    }
    try {
        oscquery::ServerInfo info;
        info.name = name ? name : "pxs";
        info.oscPort = osc_port;
        const oscquery::HttpAnswer a = oscquery::answerRequest(t->tree, info, method, target);
        if (status) *status = a.status;
        return a.body.empty() ? nullptr : duplicate(a.body);
    } catch (...) {
        if (status) *status = 500;
        return nullptr;
    }
}

int pxs_oscquery_origin_allowed(const char *origin, const char *const *own, size_t count)
{
    if (!origin) return 1;
    if (!own && count) return PXS_ERR_ARGUMENT;
    try {
        std::vector<std::string> addresses;
        for (size_t i = 0; i < count; ++i)
            if (own[i]) addresses.emplace_back(own[i]);
        return oscquery::originAllowed(origin, addresses) ? 1 : 0;
    } catch (...) {
        return PXS_ERR_INTERNAL;
    }
}

char *pxs_preset_capture(const pxs_tree *t, const char *name)
{
    const capi::Call call(t);
    if (!t) return nullptr;
    try {
        tree::Preset p = tree::capture(t->tree);
        p.name = text(name);
        return duplicate(p.toJson());
    } catch (...) {
        return nullptr;
    }
}

pxs_remote *pxs_remote_new(void)
{
    try {
        return new pxs_remote;
    } catch (...) {
        return nullptr;
    }
}

void pxs_remote_free(pxs_remote *r)
{
    delete r;
}

int pxs_remote_load(pxs_remote *r, const char *json)
{
    if (!r || !json) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, return r->tree.load(json) ? PXS_OK : PXS_ERR_MALFORMED;)
}

void pxs_remote_clear(pxs_remote *r)
{
    if (r) r->tree.clear();
}

int pxs_remote_set_value(pxs_remote *r, const char *path, const char *value_json)
{
    if (!r || !path || !value_json) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (!r->tree.find(path)) return PXS_ERR_NOT_FOUND;
        return r->tree.setValueJson(path, value_json) ? PXS_OK : PXS_ERR_MALFORMED;
    })
}

int pxs_remote_write(const pxs_remote *r, const char *path, const char *values_json, std::uint8_t **out, std::size_t *size)
{
    if (!r || !path || !values_json || !out || !size) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const oscquery::RemoteNode *node = r->tree.find(path);
        return node ? writePacket(*node, values_json, out, size) : PXS_ERR_NOT_FOUND;
    })
}

int pxs_oscquery_write(const char *path, const char *type, const char *values_json, std::uint8_t **out, std::size_t *size)
{
    if (!path || !type || !*type || !values_json || !out || !size) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        oscquery::RemoteNode node;
        node.path = path;
        node.type = type;
        node.access = 3;
        return writePacket(node, values_json, out, size);
    })
}

char *pxs_remote_node(const pxs_remote *r, const char *path)
{
    if (!r || !path) return nullptr;
    try {
        if (!r->tree.find(path)) return nullptr;
        return duplicate(oscquery::remoteNodeJson(r->tree, path));
    } catch (...) {
        return nullptr;
    }
}

char *pxs_remote_signature(const pxs_remote *r)
{
    if (!r) return nullptr;
    try {
        return duplicate(r->tree.signature());
    } catch (...) {
        return nullptr;
    }
}

char *pxs_remote_leaves(const pxs_remote *r)
{
    if (!r) return nullptr;
    try {
        // A device names its nodes as it likes: escaped as any other text
        return duplicate(pxs::core::jsonbound::dump(nlohmann::json(r->tree.leaves())));
    } catch (...) {
        return nullptr;
    }
}

int pxs_preset_recall(pxs_tree *t, const char *json)
{
    const capi::Call call(t);
    if (!t || !json) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return tree::recall(t->tree, tree::Preset::fromJson(json)).applied; })
}

} // extern "C"
