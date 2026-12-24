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

inline std::string asciiUpper(std::string s)
{
    for (char &c : s)
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return s;
}

// Without the blanks (space, tab, line ends) around it
inline std::string_view trimmed(std::string_view s)
{
    constexpr std::string_view blanks = " \t\n\r\v\f";
    const auto first = s.find_first_not_of(blanks);
    return first == std::string_view::npos ? std::string_view() : s.substr(first, s.find_last_not_of(blanks) - first + 1);
}

// The value of a hexadecimal digit, -1 for anything else
inline int hexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// "%2F" becomes "/"; a % that two hexadecimal digits do not follow stays as it is
inline std::string percentDecode(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        const int hi = s[i] == '%' && i + 2 < s.size() ? hexValue(s[i + 1]) : -1;
        const int lo = hi >= 0 ? hexValue(s[i + 2]) : -1;
        if (lo >= 0) {
            out += char(hi * 16 + lo);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

// An IPv4 address written in full, a.b.c.d: a name may begin with one (127.0.0.1.example.com), and anyone can register it. No
// leading zero: some systems read 010 as 8
inline bool isIpv4(std::string_view text)
{
    std::size_t at = 0;
    for (int part = 0; part < 4; ++part) {
        unsigned value = 0;
        std::size_t digits = 0;
        for (; at < text.size() && digits < 3 && text[at] >= '0' && text[at] <= '9'; ++at, ++digits)
            value = value * 10 + unsigned(text[at] - '0');
        if (digits == 0 || value > 255 || (digits > 1 && text[at - digits] == '0')) return false;
        if (part == 3) break;
        if (at >= text.size() || text[at] != '.') return false;
        ++at;
    }
    return at == text.size();
}

// The first bytes of a UTF-8 text, `size` at most, cut between two characters
inline std::string_view cutUtf8(std::string_view text, std::size_t size)
{
    if (size >= text.size()) return text;
    while (size > 0 && (static_cast<unsigned char>(text[size]) & 0xC0U) == 0x80U) --size;
    return text.substr(0, size);
}

inline void append(std::vector<std::uint8_t> &to, std::string_view text) { to.insert(to.end(), text.begin(), text.end()); }
inline void append(std::vector<std::uint8_t> &to, const std::vector<std::uint8_t> &more) { to.insert(to.end(), more.begin(), more.end()); }

} // namespace pxs::core::detail
