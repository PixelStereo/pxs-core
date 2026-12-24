#pragma once
// What the programs of apps/ share: the words of a command line, and running until Ctrl-C.
#include <pxs/core/app/app.h>
#include <pxs/core/app/file.h>
#include <pxs/core/value.h>

#include <charconv>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace pxs::apps {

// A word read whole as that type; false: it is not one, or it does not fit
template <class T> bool readWhole(const std::string &word, T &value)
{
    const auto end = word.data() + word.size();
    const auto read = std::from_chars(word.data(), end, value);
    return read.ec == std::errc{} && read.ptr == end;
}
inline bool readDuration(const std::string &word, double &seconds) // up to what a timer holds, in milliseconds
{
    const auto n = core::parseNumber(word);
    if (!n || !std::isfinite(*n) || *n < 0 || *n * 1000 > std::numeric_limits<int>::max()) return false;
    seconds = *n;
    return true;
}

// Walks the words. What is missing or is not of its type makes the whole line wrong: ok() is false, and the program says its usage
class Words {
public:
    explicit Words(std::vector<std::string> words) : m_words(std::move(words)) {}
    Words(int argc, char **argv) : m_words(argv + (argc > 0 ? 1 : 0), argv + argc) {}
    bool next(std::string &word) // false: no more, or something was wrong
    {
        if (!m_ok || m_at >= m_words.size()) return false;
        word = m_words[m_at++];
        return true;
    }
    std::string text()
    {
        if (m_at < m_words.size() && !m_words[m_at].empty()) return m_words[m_at++];
        m_ok = false;
        return {};
    }
    std::uint16_t port() { return whole<std::uint16_t>(); }
    int number() { return whole<int>(); }
    double seconds()
    {
        double value = 0;
        if (!readDuration(text(), value)) m_ok = false;
        return value;
    }
    void wrong() { m_ok = false; }
    bool ok() const { return m_ok; }

    // The words every application takes; false: not one of them
    bool network(const std::string &word, core::app::Options &options)
    {
        if (word == "--osc") options.oscPort = port();
        else if (word == "--http") options.httpPort = port();
        else if (word == "--local") options.localOnly = true;
        else if (word == "--no-announce") options.announce = false;
        else return false;
        return true;
    }

private:
    template <class T> T whole()
    {
        T value{};
        if (!readWhole(text(), value)) m_ok = false;
        return value;
    }
    std::vector<std::string> m_words;
    std::size_t m_at = 0;
    bool m_ok = true;
};

inline void say(const std::string &text)
{
    std::printf("%s\n", text.c_str());
    std::fflush(stdout);
}

// Writes the project of a program; false: said why
inline bool keep(const std::string &file, const std::string &text)
{
    if (core::app::writeFile(file, text)) return true;
    std::fprintf(stderr, "cannot write %s\n", file.c_str());
    return false;
}

// Ctrl-C, or whoever ends the program properly
inline void onInterrupt(void (*run)(int))
{
    std::signal(SIGINT, run);
    std::signal(SIGTERM, run);
#ifdef SIGBREAK
    std::signal(SIGBREAK, run); // Windows: Ctrl-Break, and what a script can send
#endif
}

// Until Ctrl-C, or for that long (0: no limit). The status of the program
inline int runUntilInterrupted(core::app::App &app, double seconds = 0)
{
    static core::app::App *running = nullptr;
    running = &app;
    onInterrupt([](int) { running->stop(); }); // stop() may be called from a signal handler
    if (seconds > 0) app.loop().after(int(std::ceil(seconds * 1000)), [&app] { app.stop(); });
    app.service().log = say;
    const int status = app.run();
    onInterrupt(SIG_DFL);
    return status;
}

} // namespace pxs::apps
