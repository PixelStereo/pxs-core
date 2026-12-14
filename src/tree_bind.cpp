#include <pxs/core/tree/bind.h>

namespace pxs::core::tree {

Binding &Binding::operator=(Binding &&other) noexcept
{
    if (this != &other) {
        reset();
        m_tree = other.m_tree;
        m_path = std::move(other.m_path);
        m_error = std::move(other.m_error);
        m_token = std::move(other.m_token);
    }
    return *this;
}

void Binding::reset()
{
    if (m_token.expired()) return;
    m_token.reset();
    m_tree->remove(m_path);
}

namespace {
bool validPath(const std::string &path)
{
    return path.starts_with('/') && !path.ends_with('/') && path.find("//") == std::string::npos
        && path.find_first_of(" #*,?[]{}") == std::string::npos && path.find('\0') == std::string::npos;
}
} // namespace

std::function<WriteResult()> Binding::queuedWrite(const std::string &relativePath, ValueList args) const
{
    const auto reject = [] { return WriteResult::Rejected; };
    if (m_token.expired()) return reject;
    auto path = m_path + "/" + relativePath;
    if (!validPath(path)) return reject;
    auto *node = m_tree->find(path);
    if (!node || !node->set || !(node->access & 2)) return reject;

    // A child mount may be removed independently while its parent stays registered.
    if (!node->m_writeTarget) node->m_writeTarget = std::make_shared<int>(0);
    return [tree = m_tree, token = m_token, target = std::weak_ptr<void>(node->m_writeTarget),
            path = std::move(path), values = std::move(args)] {
        if (token.expired() || target.expired()) return WriteResult::Rejected;
        return tree->write(path, values);
    };
}

Declaration::Declaration(std::string path) : m_path(std::move(path))
{
    if (!validPath(m_path)) m_error = "Invalid mount path: " + m_path;
}

Declaration::Entry &Declaration::add(std::string path, Kind kind, std::string type)
{
    if (m_error.empty() && (!validPath(path) || !path.starts_with(m_path + '/') || !m_paths.insert(path).second))
        m_error = "Invalid or duplicate declaration: " + path;
    auto &entry = *m_entries.emplace_back(std::make_unique<Entry>(std::move(path)));
    entry.kind = kind;
    entry.type = std::move(type);
    return entry;
}

namespace {

// What is wrong with one declared entry (its type, its default, its choices, its limits), or nothing
std::string problemWith(const Declaration::Entry &e)
{
    const bool numeric = e.type == "i" || e.type == "f" || e.type == "d";
    const bool vector = e.type == "ff" || e.type == "fff" || e.type == "ffff";
    if (!e.axes.empty() && (e.kind != Kind::Parameter || !vector || e.axes.size() != e.type.size()
        || e.limits || !e.unit.empty() || !std::ranges::all_of(e.axes, &ComponentDomain::valid))) {
        return "Invalid domains: " + e.path;
    }
    if (e.initial) {
        const auto &v = *e.initial;
        bool validVector = false;
        if (vector) {
            const auto values = argumentsOf(v);
            validVector = values.size() == e.type.size();
            for (size_t i = 0; validVector && i < values.size(); ++i) {
                const auto x = values[i].number();
                validVector = x && std::isfinite(*x)
                    && (!e.limits || (*x >= e.limits->first && *x <= e.limits->second))
                    && (e.axes.empty() || (*x >= e.axes[i].minimum && *x <= e.axes[i].maximum));
            }
        }
        const auto n = v.number();
        const bool validNumber = numeric && n && !v.is<bool>() && !v.is<std::string>() && std::isfinite(*n)
            && (e.type != "i" || (std::trunc(*n) == *n && *n >= INT32_MIN && *n <= INT32_MAX))
            && (e.type != "f" || std::abs(*n) <= std::numeric_limits<float>::max())
            && (!e.limits || (*n >= e.limits->first && *n <= e.limits->second));
        if (e.kind != Kind::Parameter || !(validVector || validNumber || (e.type == "s" && v.is<std::string>())
            || ((e.type == "T" || e.type == "F") && v.is<bool>()))) {
            return "Invalid default: " + e.path;
        }
    }
    if (!e.keys.empty()) {
        const std::set<std::string> keys(e.keys.begin(), e.keys.end());
        if (e.kind != Kind::Parameter || e.type != "s" || keys.size() != e.keys.size()
            || (e.initial && (!e.initial->is<std::string>() || !keys.contains(e.initial->text())))) {
            return "Invalid choices: " + e.path;
        }
    }
    if ((e.kind == Kind::Parameter && (!e.get || e.type.empty())) ||
        (e.kind == Kind::Action && !e.set) ||
        (e.increment && (!numeric || e.kind != Kind::Parameter || !std::isfinite(*e.increment) || *e.increment <= 0)) ||
        (e.limits && (e.limits->first > e.limits->second || !std::isfinite(e.limits->first)
                      || (vector && (std::abs(e.limits->first) > std::numeric_limits<float>::max()
                                  || std::abs(e.limits->second) > std::numeric_limits<float>::max()))
                      || !std::isfinite(e.limits->second) || (!numeric && !vector) || e.kind != Kind::Parameter)))
        return "Invalid descriptor: " + e.path;
    return {};
}

} // namespace

Binding Declaration::mount(Tree &tree) &&
{
    Binding binding;
    if (tree.find(m_path)) m_error = "Occupied mount: " + m_path;
    for (const auto &entry : m_entries) {
        if (!m_error.empty()) break; // the first problem is the one told
        m_error = problemWith(*entry);
    }
    if (!m_error.empty()) {
        binding.m_error = m_error;
        return binding;
    }

    auto update = tree.beginUpdate();
    Node &root = tree.add(m_path);
    root.m_mount = std::make_shared<int>(0);
    binding.m_tree = &tree;
    binding.m_path = m_path;
    binding.m_token = root.m_mount;
    for (auto &entry : m_entries) {
        auto &e = *entry;
        Node &node = tree.add(e.path);
        if (e.kind == Kind::Action) tree.addAction(e.path, e.type, std::move(e.set));
        if (e.kind == Kind::Signal) tree.addSignal(e.path, e.type);
        node.description = std::move(e.description);
        if (!e.label.empty()) node.label = std::move(e.label);
        if (!e.unit.empty()) node.unit.assign(e.type.find_first_not_of('f') == std::string::npos ? e.type.size() : 1, e.unit);
        if (e.kind != Kind::Parameter) continue;
        node.type = e.type;
        node.access = e.set ? 3 : 1;
        node.get = std::move(e.get);
        node.set = std::move(e.set);
        node.m_compareWrites = true;
        node.capturable = e.capture;
        node.m_animationAllowed = [allowed = e.animate] { return allowed; };
        node.step = e.increment;
        if (!e.keys.empty()) {
            node.setChoices(e.keys);
            if (node.set) {
                node.set = [set = std::move(node.set), keys = std::move(e.keys)](const ValueList &args) {
                    if (args.size() != 1) return false;
                    const auto *key = args.front().get<std::string>();
                    return key && std::find(keys.begin(), keys.end(), *key) != keys.end() && set(args);
                };
            }
        }
        if (e.limits && e.type.size() > 1) {
            e.axes.assign(e.type.size(), ComponentDomain{static_cast<float>(e.limits->first),
                                                       static_cast<float>(e.limits->second), e.unit});
        }
        if (!e.axes.empty()) {
            node.unit.clear();
            const bool hasUnits = std::ranges::any_of(e.axes, [](const auto &axis) { return !axis.unit.empty(); });
            node.range.reserve(node.range.size() + e.axes.size());
            for (const auto &axis : e.axes) {
                auto &range = node.range.emplace_back();
                range.min.emplace(axis.minimum);
                range.max.emplace(axis.maximum);
                if (hasUnits) node.unit.push_back(axis.unit);
            }
            if (node.set) {
                node.clip = "both";
                node.set = [set = std::move(node.set), axes = std::move(e.axes)](const ValueList &args) {
                    ValueList values = args.size() == 1 ? argumentsOf(args.front()) : args;
                    if (values.size() != axes.size()) return false;
                    for (size_t i = 0; i < axes.size(); ++i) {
                        if (values[i].is<bool>() || values[i].is<std::string>()) return false;
                        const auto x = binding_detail::convert<float>(values[i]);
                        if (!x) return false;
                        values[i] = Value(std::clamp(*x, axes[i].minimum, axes[i].maximum));
                    }
                    return set(values);
                };
            }
        } else if (e.limits) {
            const auto [low, high] = *e.limits;
            node.range.assign(e.type.size(), ArgRange{Value(low), Value(high), {}, {}});
            if (node.set) {
                node.clip = "both";
                node.set = [set = std::move(node.set), low, high](const ValueList &args) {
                    if (args.size() != 1) return false;
                    auto n = args.front().number();
                    return n && std::isfinite(*n) && set({Value(std::clamp(*n, low, high))});
                };
            }
        }
        if (e.initial) {
            node.defaultValue = [v = *e.initial] { return argumentsOf(v); };
            if (node.set) node.reset = [&node] { return node.set(node.defaultValue()); };
        }
    }
    return binding;
}

} // namespace pxs::core::tree
