// Inside pxs-core only: the head of an HTTP request (what comes before the blank line), read the same way by every server.
#pragma once

#include "text.h"

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::detail {

struct HttpHead {
    std::vector<std::string> request;           // the request line's words: method, target, version (at most three)
    std::map<std::string, std::string> headers; // names in lower case, values without the spaces around them

    std::string header(const char *name) const
    {
        const auto it = headers.find(name);
        return it == headers.end() ? std::string() : it->second;
    }
    std::string method() const { return request.empty() ? std::string() : request[0]; }
};

inline std::string httpTrimmed(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return std::string(s);
}

inline HttpHead parseHttpHead(const std::string &head)
{
    HttpHead out;
    std::size_t from = 0;
    for (bool first = true; from <= head.size(); first = false) {
        const std::size_t eol = std::min(head.find('\n', from), head.size());
        const std::string line = head.substr(from, eol - from);
        from = eol + 1;
        if (first) {
            const std::string r = httpTrimmed(line);
            std::size_t at = 0;
            while (at <= r.size() && out.request.size() < 3) {
                const std::size_t space = std::min(r.find(' ', at), r.size());
                out.request.push_back(r.substr(at, space - at));
                at = space + 1;
            }
            continue;
        }
        const std::size_t colon = line.find(':');
        if (colon != std::string::npos && colon > 0)
            out.headers[asciiLower(httpTrimmed(std::string_view(line).substr(0, colon)))] =
                httpTrimmed(std::string_view(line).substr(colon + 1));
    }
    return out;
}

} // namespace pxs::core::detail
