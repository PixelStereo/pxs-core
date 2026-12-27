#pragma once
// The files an application keeps: read whole, and written so that a full disk or a crash leaves the last good one where it was.
// Names are UTF-8, on Windows too.
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pxs::core::app {

std::filesystem::path pathOf(const std::string &utf8);
std::optional<std::string> readFile(const std::string &file); // none: it cannot be read
// Beside it, then in its place. A link stays a link: what it points to is replaced. False: nothing changed, or not all of it was written
bool writeFile(const std::string &file, std::string_view text);

// Whether no array or object of a JSON text is nested deeper than `limit`. To ask before anything reads a text that comes from outside: a
// JSON value is copied and written by functions that call themselves, and a small file of '[' ends the process
bool nestedWithin(std::string_view json, std::size_t limit = 64);

} // namespace pxs::core::app
