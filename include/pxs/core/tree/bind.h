#pragma once
#include <pxs/core/tree/model.h>

#include <algorithm>
#include <cmath>
#include <concepts>
#include <limits>
#include <set>

namespace pxs::core::tree {

// A mount owns one previously absent subtree. The weak token identifies this incarnation,
// even if a replacement has the same path or the tree is destroyed before the handle.
class Binding
{
public:
    Binding(const Binding &) = delete;
    Binding &operator=(const Binding &) = delete;
    Binding(Binding &&) noexcept = default;
    Binding &operator=(Binding &&other) noexcept;
    ~Binding() { reset(); }
    void reset();
    // Prepare and execute on the owner thread. Other threads may post the returned callable. A replacement at the same path cannot receive the write.
    [[nodiscard]] std::function<WriteResult()> queuedWrite(std::string relativePath, ValueList args) const;
    explicit operator bool() const { return !m_token.expired(); }
    const std::string &error() const { return m_error; }

private:
    friend class Declaration;
    Binding() = default;
    Tree *m_tree = nullptr;
    std::string m_path, m_error;
    std::weak_ptr<void> m_token;
};

// Build a description off-tree. No application callback runs during validation.
class Declaration
{
public:
    explicit Declaration(std::string path);
    Declaration(const Declaration &) = delete;
    Declaration &operator=(const Declaration &) = delete;

    struct Entry {
        explicit Entry(std::string address) : path(std::move(address)) {}
        const std::string path;
        Kind kind;
        std::string type;
        std::function<ValueList()> get;
        std::function<bool(const ValueList &)> set;
        std::string label, description, unit;
        std::optional<Value> initial;
        std::optional<std::pair<double, double>> limits;
        std::optional<double> increment;
        std::vector<std::string> keys;
        Entry &step(double value) { increment = value; return *this; }
        Entry &choices(std::vector<std::string> values) { keys = std::move(values); return *this; }
        bool capture = true, animate = false;

        Entry &range(double low, double high) { limits.emplace(low, high); return *this; }
        Entry &byDefault(Value value) { initial = std::move(value); return *this; }
    };

    Entry &add(std::string path, Kind kind, std::string type);
    [[nodiscard]] Binding mount(Tree &tree) &&;
    const std::string &path() const { return m_path; }

private:
    std::string m_path, m_error;
    std::set<std::string> m_paths;
    std::vector<std::unique_ptr<Entry>> m_entries;
};

namespace binding_detail {
template<class T>
constexpr char tag()
{
    if constexpr (std::same_as<T, bool>) return 'T';
    else if constexpr (std::same_as<T, int>) return 'i';
    else if constexpr (std::same_as<T, float>) return 'f';
    else if constexpr (std::same_as<T, double>) return 'd';
    else {
        static_assert(std::same_as<T, std::string>, "Use an accessor for this storage type");
        return 's';
    }
}

template<class T>
std::optional<T> convert(const Value &value)
{
    if constexpr (std::same_as<T, std::string> || std::same_as<T, bool>) {
        if (const auto *v = value.get<T>()) return *v;
    } else {
        const auto n = value.number();
        if (n && std::isfinite(*n) && *n >= std::numeric_limits<T>::lowest() && *n <= std::numeric_limits<T>::max()) {
            if constexpr (std::integral<T>)
                if (std::trunc(*n) != *n) return {};
            return static_cast<T>(*n);
        }
    }
    return {};
}

inline std::optional<Vec2> position(const ValueList &args)
{
    if (args.size() == 1) {
        if (auto v = args.front().get<Vec2>(); v && std::isfinite((*v)[0]) && std::isfinite((*v)[1]))
            return *v;
    }
    if (args.size() != 2) return {};
    Vec2 result{};
    for (size_t i = 0; i < result.size(); ++i) {
        if (args[i].is<bool>() || args[i].is<std::string>()) return {};
        auto component = convert<float>(args[i]);
        if (!component) return {};
        result[i] = *component;
    }
    return result;
}
} // namespace binding_detail

template<class T>
class Builder
{
public:
    Builder(Declaration &declaration, std::string prefix, T &object)
        : m_declaration(declaration), m_prefix(std::move(prefix)), m_object(object) {}

    template<class Get, class Set>
    Declaration::Entry &property(const std::string &name, Get get, Set set)
    {
        using V = std::remove_cvref_t<std::invoke_result_t<Get, T &>>;
        if constexpr (std::same_as<V, Vec2>) {
            auto &e = entry(name, Kind::Parameter, "ff");
            e.get = [obj = &m_object, get] {
                const auto v = std::invoke(get, *obj);
                return ValueList{v[0], v[1]};
            };
            e.set = [obj = &m_object, set](const ValueList &args) {
                auto v = binding_detail::position(args);
                return v && std::invoke(set, *obj, *v);
            };
            return e;
        } else {
            auto &e = entry(name, Kind::Parameter, std::string(1, binding_detail::tag<V>()));
            e.get = [obj = &m_object, get] { return ValueList{Value(std::invoke(get, *obj))}; };
            e.set = [obj = &m_object, set](const ValueList &args) {
                if (args.size() != 1) return false;
                auto v = binding_detail::convert<V>(args.front());
                return v && std::invoke(set, *obj, *v);
            };
            return e;
        }
    }

    template<class V>
    Declaration::Entry &field(const std::string &name, V T::*member)
    {
        return property(name, member, [member](T &obj, const V &v) { obj.*member = v; return true; });
    }

    template<class F>
    Declaration::Entry &action(const std::string &name, F callback, std::string type = "N")
    {
        auto &e = entry(name, Kind::Action, std::move(type));
        e.set = [obj = &m_object, callback](const ValueList &args) {
            return std::invoke(callback, *obj, args);
        };
        return e;
    }

    Declaration::Entry &signal(const std::string &name, std::string type = "N")
    {
        return entry(name, Kind::Signal, std::move(type));
    }

    template<class Base> requires std::derived_from<T, Base>
    void base()
    {
        Builder<Base> b(m_declaration, m_prefix, m_object);
        Base::describe(b);
    }

    template<class Child>
    void child(const std::string &name, Child T::*member)
    {
        auto &container = entry(name, Kind::Container, {});
        Builder<Child> b(m_declaration, container.path, m_object.*member);
        Child::describe(b);
    }

private:
    Declaration::Entry &entry(const std::string &name, Kind kind, std::string type)
    {
        return m_declaration.add(m_prefix + "/" + name, kind, std::move(type));
    }
    Declaration &m_declaration;
    std::string m_prefix;
    T &m_object;
};

template<class T>
[[nodiscard]] Binding bind(Tree &tree, std::string path, T &object)
{
    Declaration declaration(std::move(path));
    Builder<T> builder(declaration, declaration.path(), object);
    T::describe(builder);
    return std::move(declaration).mount(tree);
}

} // namespace pxs::core::tree
