#include <pxs/core/app/file.h>

#include <fstream>

namespace pxs::core::app {

std::filesystem::path pathOf(const std::string &utf8)
{
    return std::u8string(utf8.begin(), utf8.end());
}

std::optional<std::string> readFile(const std::string &name)
{
    const std::filesystem::path file = pathOf(name);
    std::error_code error;
    if (std::filesystem::is_directory(file, error)) return {}; // some libraries open a folder and read nothing
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::string text;
    char block[65536];
    while (in.read(block, sizeof block) || in.gcount()) text.append(block, std::size_t(in.gcount()));
    if (in.bad()) return {};
    return text;
}

bool writeFile(const std::string &file, std::string_view text)
{
    const auto write = [&text](const std::filesystem::path &to) {
        std::ofstream out(to, std::ios::binary | std::ios::trunc);
        out.write(text.data(), std::streamsize(text.size()));
        out.close(); // what the buffer still held may not fit on the disk
        return bool(out);
    };
    std::error_code error;
    const std::filesystem::path named = pathOf(file);
    std::filesystem::path target = std::filesystem::canonical(named, error); // a link stays a link: what it points to is replaced
    if (error) target = named;
    const auto status = std::filesystem::status(target, error);
    if (std::filesystem::exists(status) && !std::filesystem::is_regular_file(status)) return write(target);
    // Beside it, then in its place: a full disk or a crash leaves the project as it was
    std::filesystem::path part = target;
    part += ".part";
    if (!std::ofstream(part, std::ios::binary)) return write(target); // a folder that takes no new file (a sandbox grants one file)
    bool saved = write(part);
    if (saved && std::filesystem::exists(status)) {
        std::filesystem::permissions(part, status.permissions(), error); // as good as the disk allows
    }
    if (saved) {
        std::filesystem::rename(part, target, error);
        saved = !error;
    }
    if (!saved) std::filesystem::remove(part, error);
    return saved;
}

bool nestedWithin(std::string_view json, std::size_t limit)
{
    std::size_t depth = 0;
    bool text = false;
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (text) {
            if (c == '\\') ++i; // the character after it does not end the text
            else text = c != '"';
        } else if (c == '"') text = true;
        else if (c == '[' || c == '{') {
            if (++depth > limit) return false;
        } else if ((c == ']' || c == '}') && depth) --depth;
    }
    return true;
}

} // namespace pxs::core::app
