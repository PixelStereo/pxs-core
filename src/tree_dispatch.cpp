#include <pxs/core/tree/model.h>

#include <pxs/core/tree/osc_bridge.h>

#include "tree_path.h"

namespace pxs::core::tree {
namespace {

void collect(Node &node, const std::vector<std::string> &pattern, std::size_t at, std::vector<Node *> &out)
{
    if (at == pattern.size()) {
        out.push_back(&node);
        return;
    }
    for (const auto &entry : node.children())
        if (osc::match(pattern[at], entry.first)) collect(*entry.second, pattern, at + 1, out);
}

} // namespace

std::vector<Node *> Tree::match(const std::string &pattern) const
{
    requireOwner();
    std::vector<Node *> out;
    collect(const_cast<Node &>(m_root), detail::segments(pattern), 0, out);
    return out;
}

int Tree::apply(const osc::Message &message) const
{
    ValueList args;
    args.reserve(message.args.size());
    for (std::size_t i = 0; i < message.args.size(); ++i) {
        const char tag = i < message.types.size() ? message.types[i] : '\0';
        if (tag != '[' && tag != ']') args.push_back(fromOsc(message.args[i])); // the brackets of an array hold no value
    }
    return apply(message.address, args);
}

int Tree::apply(const std::string &address, const ValueList &args) const
{
    // Literal addresses need neither a wildcard traversal nor a reconstructed path.
    if (address.find_first_of(" #*,?[]{}") == std::string::npos)
        return write(address, args) != WriteResult::Rejected;
    // The paths first: a handler may remove a node of the list (or the tree) while the others are written
    std::vector<std::string> paths;
    for (const Node *node : match(address)) paths.push_back(node->path());
    int accepted = 0;
    for (const std::string &path : paths)
        if (write(path, args) != WriteResult::Rejected) ++accepted;
    return accepted;
}

void Tree::setOutput(std::function<void(const osc::Message &)> output)
{
    requireOwner();
    if (!output) {
        m_output = {};
        return;
    }
    m_output = [send = std::move(output)](const Node &node, const ValueList &args) {
        if (node.kind() != Kind::Signal) {
            send(message(node));
            return;
        }
        osc::Message m;
        m.address = node.path();
        if (node.type != "N") {
            m.types = node.type;
            m.args = toOscArguments(node.type, args);
        }
        send(m);
    };
}

osc::Message Tree::message(const Node &node)
{
    osc::Message m;
    m.address = node.path();
    if (node.type == "T" || node.type == "F") {
        const ValueList v = node.get ? node.get() : ValueList();
        m.types = !v.empty() && v[0].truthy() ? "T" : "F";
    } else if (node.get && node.type != "N") {
        m.types = node.type;
        m.args = toOscArguments(node.type, node.get());
    }
    return m;
}

} // namespace pxs::core::tree
