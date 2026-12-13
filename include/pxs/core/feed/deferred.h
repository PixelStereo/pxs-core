#pragma once
// Changes asked while a pass is running, made when it ends.
//
// A pass walks a structure (the interactions' list, the animations) and calls the application's own code on the way; that code may ask
// to change the very structure being walked. Refusing it loses the application's intent, and walking a copy makes every pass pay for
// the copy. Here the change is kept and made, in the order it was asked, once the pass is over: what a pass sees never changes under it.
//
// A pass that ends because an exception leaves it drops what was kept (the work it belonged to did not finish); a change that throws while
// they are made stops the rest, and the exception goes on to the one who ended the pass.
//
// Header-only, no dependency beyond the C++20 standard library. One thread: the one that runs the passes (what is asked from another
// thread goes through the owner's own queue, as `Runner::feed` does).
#include <cstddef>
#include <exception>
#include <functional>
#include <utility>
#include <vector>

namespace pxs::core {

class Deferred
{
public:
    Deferred() = default;
    Deferred(const Deferred &) = delete;
    Deferred &operator=(const Deferred &) = delete;

    // Inside a pass, or making the changes it kept: what is asked now is `later(...)`, not done
    bool running() const noexcept { return m_depth > 0 || m_making; }

    // Runs `change` now, or when the outermost pass ends. Asked while the changes are made, it waits its turn behind them: the order
    // of the asking is the order of the doing
    template<class Change>
    void later(Change &&change)
    {
        if (running()) m_changes.emplace_back(std::forward<Change>(change));
        else change();
    }

    // A pass, for as long as it lives; the changes are made when the outermost one ends
    class Pass
    {
    public:
        explicit Pass(Deferred &d) noexcept : m_d(d), m_unwinding(std::uncaught_exceptions()) { ++m_d.m_depth; }
        Pass(const Pass &) = delete;
        Pass &operator=(const Pass &) = delete;
        ~Pass() noexcept(false) { m_d.finish(std::uncaught_exceptions() > m_unwinding); }

    private:
        Deferred &m_d;
        int m_unwinding;
    };

private:
    void finish(bool abandoned)
    {
        if (--m_depth > 0 || m_making) return;
        if (abandoned) {
            m_changes.clear();
            return;
        }
        struct Making { // whatever happens, the next pass starts clean
            Deferred &d;
            explicit Making(Deferred &x) noexcept : d(x) { d.m_making = true; }
            ~Making()
            {
                d.m_changes.clear();
                d.m_making = false;
            }
        } making(*this);
        for (std::size_t i = 0; i < m_changes.size(); ++i) { // those asked meanwhile are at the end: taken in turn
            const std::function<void()> change = std::move(m_changes[i]);
            change();
        }
    }

    int m_depth = 0;
    bool m_making = false;
    std::vector<std::function<void()>> m_changes;
};

} // namespace pxs::core
