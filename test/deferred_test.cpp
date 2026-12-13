// What is asked during a pass is made when the outermost one ends, in order; an exception drops it
#include <pxs/core/feed/deferred.h>

#include "check.h"

#include <stdexcept>
#include <string>

using pxs::core::Deferred;

namespace {

void madeAtOnceOutsideAPass()
{
    Deferred d;
    int n = 0;
    d.later([&] { ++n; });
    CHECK_EQ(n, 1);
    CHECK(!d.running());
}

void madeInOrderWhenTheOutermostPassEnds()
{
    Deferred d;
    std::string order;
    {
        const Deferred::Pass outer(d);
        d.later([&] { order += 'a'; });
        {
            const Deferred::Pass inner(d); // nested: the end of the inner one makes nothing
            d.later([&] { order += 'b'; });
        }
        CHECK(order.empty() && d.running());
        d.later([&] {
            order += 'c';
            d.later([&] { order += 'e'; }); // asked while they are made: after those already waiting
        });
        d.later([&] { order += 'd'; });
    }
    CHECK_EQ(order, std::string("abcde"));
    CHECK(!d.running());
}

void anExceptionDropsWhatWasKept()
{
    Deferred d;
    int n = 0;
    try {
        const Deferred::Pass pass(d);
        d.later([&] { ++n; });
        throw std::runtime_error("the step failed");
    } catch (const std::exception &) {
    }
    CHECK_EQ(n, 0);
    d.later([&] { ++n; }); // and the next pass starts clean
    CHECK_EQ(n, 1);
}

void aChangeThatThrowsStopsTheRestAndLeavesItClean()
{
    Deferred d;
    int n = 0;
    bool thrown = false;
    try {
        const Deferred::Pass pass(d);
        d.later([&] { throw std::runtime_error("no"); });
        d.later([&] { ++n; });
    } catch (const std::runtime_error &) {
        thrown = true;
    }
    CHECK(thrown && n == 0 && !d.running());
    {
        const Deferred::Pass pass(d);
        d.later([&] { ++n; });
    }
    CHECK_EQ(n, 1);
}

} // namespace

int main()
{
    madeAtOnceOutsideAPass();
    madeInOrderWhenTheOutermostPassEnds();
    anExceptionDropsWhatWasKept();
    aChangeThatThrowsStopsTheRestAndLeavesItClean();
    return pxs_test::finish("deferred");
}
