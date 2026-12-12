#pragma once
#include <string>
#include <vector>

namespace pxs::core::tree::detail {

inline std::vector<std::string> segments(const std::string &path)
{
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            if (i > start) out.push_back(path.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

} // namespace pxs::core::tree::detail
