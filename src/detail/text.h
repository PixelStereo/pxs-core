// Inside pxs-core only: what several modules need to say about bytes and ASCII text.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::detail {

// ASCII only: DNS names and HTTP header names are compared this way, whatever the program's locale
inline char asciiLower(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }

inline std::string asciiLower(std::string s)
{
    for (char &c : s) c = asciiLower(c);
    return s;
}

inline void append(std::vector<std::uint8_t> &to, std::string_view text) { to.insert(to.end(), text.begin(), text.end()); }
inline void append(std::vector<std::uint8_t> &to, const std::vector<std::uint8_t> &more) { to.insert(to.end(), more.begin(), more.end()); }

} // namespace pxs::core::detail
