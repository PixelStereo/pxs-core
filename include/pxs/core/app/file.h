#pragma once
// The files an application keeps: read whole, and written so that a full disk or a crash leaves the last good one where it was.
// Names are UTF-8, on Windows too.
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pxs::core::app {

std::filesystem::path pathOf(const std::string &utf8);
std::optional<std::string> readFile(const std::string &file); // none: it cannot be read
// Beside it, then in its place. A link stays a link: what it points to is replaced. False: nothing changed, or not all of it was written
bool writeFile(const std::string &file, std::string_view text);

} // namespace pxs::core::app
