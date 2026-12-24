#include <pxs/core/tree/model.h>

#include "tree_path.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <utility>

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

void Tree::wrongThread()
{
    std::fputs("pxs: a Tree was used from a thread other than the one that made it\n", stderr);
    std::abort();
}

Node &Tree::add(const std::string &path)
{
    requireOwner();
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

Node &Tree::declare(const std::string &path)
{
    auto update = beginUpdate();
    Node &node = add(path);
    metadataChanged(node.path());
    retireHandler(node);
    node.clearBinding();
    node.m_kind = Kind::Parameter;
    return node;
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
    m_lastSignal.reset();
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
    Node &node = declare(path);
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
    Node &node = declare(path);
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
    if (node->type != "N") node->m_lastSignal = args;
    const Hold hold(*this);
    if (m_output) m_output(*node, args);
    notify(*node, args);
    return true;
}

bool Tree::changed(const std::string &path) const
{
    const Node *node = find(path);
    if (!node || node->kind() != Kind::Parameter) return false;
    const Hold hold(*this);
    if (m_output) m_output(*node, {});
    notify(*node);
    return true;
}

bool Tree::fireIfChanged(const std::string &path, const ValueList &args) const
{
    const Node *node = find(path);
    if (!node || node->m_kind != Kind::Signal || node->isContainer()) return false;
    if (node->type == "N") return fire(path, args); // an impulse: every one of them is one
    if (node->m_lastSignal == args) return false;
    return fire(path, args);
}

Node *Tree::find(const std::string &path) const
{
    requireOwner();
    const Node *node = &m_root;
    std::string_view rest(path);
    while (!rest.empty()) {
        const auto split = rest.find('/');
        const auto part = rest.substr(0, split);
        if (!part.empty()) {
            if (part.find_first_of(" #*,?[]{}") == std::string_view::npos) {
                const auto child = node->m_children.find(part);
                if (child == node->m_children.end()) return nullptr;
                node = child->second.get();
            } else {
                node = node->child(cleanName(std::string(part)));
                if (!node) return nullptr;
            }
        }
        if (split == std::string_view::npos) break;
        rest.remove_prefix(split + 1);
    }
    return const_cast<Node *>(node);
}

void Tree::retire(std::unique_ptr<Node> node)
{
    node->m_parent = nullptr; // no longer in the tree: attached() says so
    if (m_holds) m_graveyard.push_back(std::move(node));
}

void Tree::retireHandler(Node &node)
{
    if (m_holds && (node.set || node.m_owner)) m_replaced.push_back({std::move(node.m_owner), std::move(node.set)});
}

Tree::Hold::~Hold()
{
    if (--tree.m_holds) return;
    const auto nodes = std::exchange(tree.m_graveyard, {}); // what goes with them may come back to the tree
    const auto handlers = std::exchange(tree.m_replaced, {});
}

bool Tree::attached(const Node &node) const
{
    const Node *top = &node;
    while (top->m_parent) top = top->m_parent;
    return top == &m_root;
}

bool Tree::remove(const std::string &path)
{
    requireOwner();
    Node *node = find(path);
    if (!node || !node->m_parent) return false;
    const std::string removedPath = node->path();
    const std::string name = node->m_name;
    auto owned = node->m_parent->m_children.extract(name);
    const bool removed = !owned.empty();
    if (removed) {
        retire(std::move(owned.mapped()));
        publish(removedPath, Change::Removed);
    }
    return removed;
}

void Tree::clear()
{
    requireOwner();
    auto children = std::move(m_root.m_children);
    m_root.m_children.clear();
    for (auto &entry : children) retire(std::move(entry.second));
    m_root.description.clear();
    publish("/", Change::Cleared);
}

WriteResult Tree::write(const std::string &path, const ValueList &args) const
{
    Node *node = find(path);
    if (!node || !(node->access & 2) || node->locked || !node->set) return WriteResult::Rejected;
    return invoke(*node, [&] { return node->set(args); });
}

template<class Setter>
WriteResult Tree::invoke(const Node &target, Setter setter) const
{
    const Hold hold(*this);
    const auto *node = &target;
    const auto before = node->m_compareWrites ? node->get() : ValueList{};
    // A write may cause another one (a mapping that drives a second node): each keeps its own state
    const Node *outer = m_applying;
    const bool outerNotified = m_applyNotified;
    bool ok = false, told = false;
    {
        struct Restore { // the handler may throw
            const Tree &tree;
            const Node *applying;
            bool notified;
            ~Restore()
            {
                tree.m_applying = applying;
                tree.m_applyNotified = notified;
            }
        } restore{*this, outer, outerNotified};
        m_applying = node;
        m_applyNotified = false;
        ok = setter();
        told = m_applyNotified;
    }
    WriteResult result = WriteResult::Rejected;
    if (ok) {
        if (!m_graveyard.empty() && !attached(*node)) result = WriteResult::Changed; // removed by its own handler: nothing to compare or tell
        else if (node->m_compareWrites && before == node->get()) result = WriteResult::Unchanged;
        else {
            if (!told) notify(*node);
            result = WriteResult::Changed;
        }
    }
    return result;
}

int Tree::addObserver(Observer observer)
{
    requireOwner();
    const int id = m_nextObserver++;
    m_observers.add(id, std::move(observer));
    return id;
}

void Tree::removeObserver(int id)
{
    requireOwner();
    m_observers.remove(id);
}

void Tree::notify(const Node &node, const ValueList &args) const
{
    if (&node == m_applying) m_applyNotified = true;
    const auto observers = m_observers.entries;
    if (!observers || observers->empty()) return;
    const Hold hold(*this);
    const ValueList value = args.empty() && node.get && node.kind() == Kind::Parameter ? node.get() : args;
    for (const auto &[id, observer] : *observers) {
        if (!m_graveyard.empty() && !attached(node)) return; // removed by the one before: it has no path any more
        if (*observer) (*observer)(node, value);
    }
}

bool Tree::setLocked(const std::string &path, bool locked)
{
    Node *node = find(path);
    if (!node) return false;
    if (node->locked == locked) return true;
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
    requireOwner();
    std::vector<std::string> out;
    collectLocked(m_root, out);
    return out;
}

void Tree::setLockedPaths(const std::vector<std::string> &paths)
{
    requireOwner();
    std::set<Node *> requested;
    std::set<std::string> pending;
    for (const auto &path : paths) {
        if (auto *node = find(path)) requested.insert(node);
        else pending.insert(path);
    }
    m_pendingLocks.assign(pending.begin(), pending.end());
    std::vector<Node *> changed;
    const auto restore = [&](auto &self, Node &node) -> void {
        if (node.locked != requested.contains(&node)) {
            node.locked = !node.locked;
            changed.push_back(&node);
        }
        for (auto &entry : node.children()) self(self, *entry.second);
    };
    restore(restore, m_root);
    const Hold hold(*this);
    for (const auto *node : changed) notify(*node); // one that an observer removed is kept, and not told
}

bool Tree::reset(const std::string &path) const
{
    Node *node = find(path);
    if (!node || node->locked || !node->reset) return false;
    return invoke(*node, node->reset) != WriteResult::Rejected;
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
    requireOwner();
    std::vector<std::string> out;
    checkNode(m_root, out);
    return out;
}


} // namespace pxs::core::tree
