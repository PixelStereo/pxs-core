#include <pxs/core/tree/model.h>

namespace pxs::core::tree {

void Tree::setStructureObserver(StructureObserver observer)
{
    if (observer) m_listeners[0] = std::make_shared<StructureObserver>(std::move(observer));
    else m_listeners.erase(0);
}

int Tree::addStructureObserver(StructureObserver observer)
{
    const int id = m_nextObserver++;
    m_listeners.emplace(id, std::make_shared<StructureObserver>(std::move(observer)));
    return id;
}

void Tree::removeStructureObserver(int id)
{
    if (id > 0) m_listeners.erase(id);
}

bool Tree::metadataChanged(const std::string &path)
{
    const auto *node = find(path);
    if (!node) return false;
    publish(node->path(), Change::Updated);
    return true;
}

void Tree::dispatch(const std::string &path, Change change)
{
    // A listener can detach itself, replace the compatibility slot or subscribe another listener.
    const auto listeners = m_listeners;
    for (const auto &[id, listener] : listeners)
        if (*listener) (*listener)(path, change);
}

Tree::Update::~Update()
{
    if (--m_tree.m_depth) return;
    auto pending = std::exchange(m_tree.m_pending, {});
    for (const auto &[path, change] : pending) m_tree.dispatch(path, change);
}

void Tree::publish(const std::string &path, Change change)
{
    if (!m_depth) return dispatch(path, change);

    // Events describe whole subtrees at commit time. Only keep the highest affected paths.
    if (change == Change::Cleared) {
        m_pending.clear();
        m_pending.emplace("/", change);
        return;
    }
    if (m_pending.contains("/")) return;
    for (auto pos = path.find('/', 1); pos != std::string::npos; pos = path.find('/', pos + 1))
        if (m_pending.contains(path.substr(0, pos))) return;

    const auto prefix = path == "/" ? path : path + '/';
    for (auto it = m_pending.lower_bound(prefix); it != m_pending.end() && it->first.starts_with(prefix);)
        it = m_pending.erase(it);

    auto [it, inserted] = m_pending.emplace(path, change);
    if (inserted || change == Change::Updated) return;
    if (it->second == Change::Added && change == Change::Removed)
        m_pending.erase(it); // transient
    else if (change == Change::Added)
        it->second = Change::Updated; // replacement
    else
        it->second = change;
}

} // namespace pxs::core::tree
