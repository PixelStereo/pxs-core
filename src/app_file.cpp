#include <pxs/core/app/file.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace pxs::core::app {

std::optional<std::string> readFile(const std::string &file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::ostringstream text;
    text << in.rdbuf(); // the stream keeps a failed read to itself (a folder opens on Linux); an iterator on the buffer throws it
    if (text.bad()) return {};
    return text.str();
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
    const std::filesystem::path named(file);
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

} // namespace pxs::core::app
