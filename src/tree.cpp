#include <pxs/core/tree/model.h>

#include <algorithm>
#include "tree_path.h"

namespace pxs::core::tree {
namespace {

// OSC does not allow a space or any of  # * , ? [ ] { }  in the name of a container or a method: they become '_'
std::string cleanName(std::string name)
{
    for (char &c : name)
        if (c == ' ' || c == '#' || c == '*' || c == ',' || c == '?' || c == '[' || c == ']' || c == '{' || c == '}') c = '_';
    return name;
}
std::vector<std::string> names(const std::string &path)
{
    std::vector<std::string> out = detail::segments(path);
    for (std::string &name : out) name = cleanName(std::move(name));
    return out;
}

} // namespace

std::string Node::path() const
{
    if (!m_parent) return "/";
    const std::string up = m_parent->path();
    return (up == "/" ? std::string() : up) + '/' + m_name;
}

Node *Node::child(const std::string &name) const
{
    const auto it = m_children.find(name);
    return it == m_children.end() ? nullptr : it->second.get();
}

Node &Tree::add(const std::string &path)
{
    Node *node = &m_root;
    std::string made; // the highest node this call makes
    for (const std::string &name : names(path)) {
        auto &slot = node->m_children[name];
        if (!slot) {
            slot.reset(new Node);
            slot->m_name = name;
            slot->m_parent = node;
            if (made.empty()) made = slot->path();
            if (!m_pendingLocks.empty()) {
                const std::string at = slot->path();
                const auto pending = std::find(m_pendingLocks.begin(), m_pendingLocks.end(), at);
                if (pending != m_pendingLocks.end()) {
                    slot->locked = true;
                    m_pendingLocks.erase(std::remove(m_pendingLocks.begin(), m_pendingLocks.end(), at), m_pendingLocks.end());
                }
            }
        }
        node = slot.get();
    }
    if (!made.empty()) publish(made, Change::Added);
    return *node;
}

void Node::setChoices(const std::vector<std::string> &choices)
{
    range.resize(1);
    auto &arg = range.front();
    arg = {};
    for (const auto &key : choices) arg.vals.emplace_back(key);
}

void Node::clearBinding()
{
    get = {};
    set = {};
    reset = {};
    defaultValue = {};
    m_compareWrites = false;
    m_animationAllowed = {};
    m_owner.reset();
    m_writeTarget.reset();
    capturable = true;
    range.clear();
    step.reset();
    clip.clear();
    extendedType.clear();
    unit.clear();
}

Node &Tree::addAction(const std::string &path, const std::string &type, std::function<bool(const ValueList &)> handler,
                      const std::string &description)
{
    auto update = beginUpdate();
    Node &node = add(path);
    metadataChanged(node.path());
    node.clearBinding();
    node.m_kind = Kind::Action;
    if (node.label.empty()) node.label = node.name();
    node.type = type.empty() ? "N" : type;
    node.access = 2;
    node.description = description;
    node.get = nullptr;
    node.set = std::move(handler);
    return node;
}

Node &Tree::addSignal(const std::string &path, const std::string &type, const std::string &description)
{
    auto update = beginUpdate();
    Node &node = add(path);
    metadataChanged(node.path());
    node.clearBinding();
    node.m_kind = Kind::Signal;
    if (node.label.empty()) node.label = node.name();
    node.type = type.empty() ? "N" : type;
    node.access = 1;
    node.description = description;
    node.get = nullptr;
    node.set = nullptr;
    return node;
}

bool Tree::fire(const std::string &path, const ValueList &args) const
{
    const Node *node = find(path);
    if (!node || node->m_kind != Kind::Signal || node->isContainer()) return false;
    if (m_output) m_output(*node, args);
    notify(*node, args);
    return true;
}

bool Tree::changed(const std::string &path) const
{
    const Node *node = find(path);
    if (!node || node->kind() != Kind::Parameter) return false;
    if (m_output) m_output(*node, {});
    notify(*node);
    return true;
}

bool Tree::fireIfChanged(const std::string &path, const ValueList &args) const
{
    const Node *node = find(path);
    if (!node || node->m_kind != Kind::Signal || node->isContainer()) return false;
    if (node->type == "N") return fire(path, args); // an impulse: every one of them is one
    auto &last = m_fired[path];
    if (last == args) return false; // the same as what it said last: not again
    last = args;
    return fire(path, args);
}

Node *Tree::find(const std::string &path) const
{
    const Node *node = &m_root;
    for (const std::string &name : names(path)) {
        node = node->child(name);
        if (!node) return nullptr;
    }
    return const_cast<Node *>(node);
}

bool Tree::remove(const std::string &path)
{
    Node *node = find(path);
    if (!node || !node->m_parent) return false;
    const std::string removedPath = node->path();
    const bool removed = node->m_parent->m_children.erase(node->m_name) > 0;
    if (removed) { // what it fired last is not what it will fire first, when it comes back
        m_fired.erase(removedPath);
        for (auto it = m_fired.lower_bound(removedPath + '/'); it != m_fired.end() && it->first.compare(0, removedPath.size() + 1, removedPath + '/') == 0;)
            it = m_fired.erase(it);
    }
    if (removed) publish(removedPath, Change::Removed);
    return removed;
}

void Tree::clear()
{
    m_root.m_children.clear();
    m_root.description.clear();
    m_fired.clear();
    publish("/", Change::Cleared);
}

WriteResult Tree::write(const std::string &path, const ValueList &args) const
{
    Node *node = find(path);
    if (!node || !(node->access & 2) || node->locked || !node->set) return WriteResult::Rejected;
    const auto before = node->m_compareWrites ? node->get() : ValueList{};
    // A write may cause another one (a mapping that drives a second node): each keeps its own state
    const Node *outer = m_applying;
    const bool outerNotified = m_applyNotified;
    m_applying = node;
    m_applyNotified = false;
    const bool ok = node->set(args);
    const bool told = m_applyNotified;
    m_applying = outer;
    m_applyNotified = outerNotified;
    if (!ok) return WriteResult::Rejected;
    if (node->m_compareWrites && before == node->get()) return WriteResult::Unchanged;
    if (!told) notify(*node);
    return WriteResult::Changed;
}

int Tree::addObserver(Observer observer)
{
    auto next = std::make_shared<std::vector<std::pair<int, Observer>>>(m_observers ? *m_observers : std::vector<std::pair<int, Observer>>());
    next->emplace_back(m_nextObserver, std::move(observer));
    m_observers = next;
    return m_nextObserver++;
}

void Tree::removeObserver(int id)
{
    if (!m_observers) return;
    auto next = std::make_shared<std::vector<std::pair<int, Observer>>>();
    for (const auto &entry : *m_observers)
        if (entry.first != id) next->push_back(entry);
    m_observers = next;
}

void Tree::notify(const Node &node, const ValueList &args) const
{
    if (&node == m_applying) m_applyNotified = true;
    if (!m_observers || m_observers->empty()) return;
    const auto observers = m_observers; // an observer may add or remove observers: it sees the list as it was
    const ValueList value = args.empty() && node.get && node.kind() == Kind::Parameter ? node.get() : args;
    for (const auto &entry : *observers) entry.second(node, value);
}

bool Tree::setLocked(const std::string &path, bool locked)
{
    Node *node = find(path);
    if (!node) return false;
    node->locked = locked;
    notify(*node);
    return true;
}

namespace {
void collectLocked(const Node &node, std::vector<std::string> &out)
{
    if (node.locked) out.push_back(node.path());
    for (const auto &entry : node.children()) collectLocked(*entry.second, out);
}
} // namespace

std::vector<std::string> Tree::lockedPaths() const
{
    std::vector<std::string> out;
    collectLocked(m_root, out);
    return out;
}

void Tree::setLockedPaths(const std::vector<std::string> &paths)
{
    m_pendingLocks.clear();
    for (const std::string &path : paths) {
        if (Node *node = find(path)) node->locked = true;
        else m_pendingLocks.push_back(path);
    }
}

bool Tree::reset(const std::string &path) const
{
    Node *node = find(path);
    if (!node || node->locked || !node->reset || !node->reset()) return false;
    notify(*node);
    return true;
}

namespace {
bool numericTags(const std::string &type)
{
    bool any = false;
    for (char c : type) {
        if (c == '[' || c == ']') continue;
        if (c != 'f' && c != 'i' && c != 'd' && c != 'h') return false;
        any = true;
    }
    return any;
}

void checkNode(const Node &n, std::vector<std::string> &out)
{
    if (n.hasValue() && n.kind() == Kind::Parameter) {
        const std::string at = n.path();
        if (n.type.empty()) out.push_back(at + ": a parameter without TYPE");
        if (n.access == 0) out.push_back(at + ": a parameter without ACCESS");
        if ((n.access & 1) && !n.get) out.push_back(at + ": readable but has no VALUE (no getter)");
        // A node that is only written has no state: it is an action, and says nothing of a range or a default
        if ((n.access & 1) && numericTags(n.type)) {
            if (n.range.empty()) out.push_back(at + ": numeric but has no RANGE");
            if (n.access == 3 && !n.defaultValue) out.push_back(at + ": numeric, read and written, but has no DEFAULT_VALUE");
        }
    }
    for (const auto &c : n.children()) checkNode(*c.second, out);
}
} // namespace

std::vector<std::string> Tree::check() const
{
    std::vector<std::string> out;
    checkNode(m_root, out);
    return out;
}


} // namespace pxs::core::tree
