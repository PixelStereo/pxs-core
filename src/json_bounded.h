// Inside pxs-core only: a JSON text from outside, read within a nesting limit, and one of ours written.
//
// nlohmann's parser and destructor do not recurse, but copying a value does, and so do the walks over it (a nested array flattened, a range
// of ranges). A text of a few million '[' parses fine and then overflows the stack at the first copy: the nesting is measured here, with a
// stack of our own, before anything else touches the value.
#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pxs::core::jsonbound {

inline constexpr std::size_t kJsonMaxDepth = 64; // nesting of a document read from outside (interaction::kMaxDepth is the same number)

// True when no array or object is nested deeper than `limit` (a scalar is depth 0, the top-level container is depth 1)
inline bool withinDepth(const nlohmann::json &root, std::size_t limit = kJsonMaxDepth)
{
    std::vector<std::pair<const nlohmann::json *, std::size_t>> stack{{&root, 1}};
    while (!stack.empty()) {
        const auto [node, depth] = stack.back();
        stack.pop_back();
        if (!node->is_structured()) continue;
        if (depth > limit) return false;
        for (const nlohmann::json &child : *node)
            if (child.is_structured()) stack.emplace_back(&child, depth + 1);
    }
    return true;
}

// As nlohmann::json::parse(text, nullptr, false): a discarded value when the text is not JSON, and also when it is nested too deep
inline nlohmann::json parseBounded(std::string_view text, std::size_t limit = kJsonMaxDepth)
{
    nlohmann::json value = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
    if (!value.is_discarded() && !withinDepth(value, limit)) return nlohmann::json(nlohmann::json::value_t::discarded);
    return value;
}

// An object from outside; anything else: an empty one
inline nlohmann::json parseObject(std::string_view text)
{
    nlohmann::json value = parseBounded(text);
    return value.is_object() ? value : nlohmann::json::object();
}

// As text. A byte that is not UTF-8 is written as U+FFFD: nlohmann would throw
inline std::string dump(const nlohmann::json &value)
{
    return value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

} // namespace pxs::core::jsonbound
