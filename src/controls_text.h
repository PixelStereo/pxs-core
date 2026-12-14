#pragma once
// The text the controls keep: lengths are counted in characters of a UTF-8 text, never in the bytes of half of one
#include <cstddef>
#include <string>

namespace pxs::core::controls::text {

// The first `n` characters of a UTF-8 text
inline std::string left(const std::string &s, std::size_t n)
{
    std::size_t i = 0, chars = 0;
    while (i < s.size() && chars < n) {
        ++i;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        ++chars;
    }
    return s.substr(0, i);
}

// How many characters a UTF-8 text has
inline std::size_t characters(const std::string &s)
{
    std::size_t n = 0;
    for (const char ch : s)
        if ((static_cast<unsigned char>(ch) & 0xC0) != 0x80) ++n;
    return n;
}

// Its text without the spaces, tabs and line ends around it
inline std::string trimmed(const std::string &s)
{
    const auto blank = [](char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; };
    std::size_t a = 0, b = s.size();
    while (a < b && blank(s[a])) ++a;
    while (b > a && blank(s[b - 1])) --b;
    return s.substr(a, b - a);
}

} // namespace pxs::core::controls::text
