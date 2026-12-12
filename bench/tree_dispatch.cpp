// Single-threaded microbenchmark. Counts ordinary C++ heap allocations during dispatch.
#include <pxs/core/tree/model.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>

static std::size_t allocations;
void *operator new(std::size_t n)
{
    ++allocations;
    if (void *p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main()
{
    using namespace pxs::core;
    constexpr int repetitions = 100000;
    std::puts("siblings,method,ns_per_call,allocations_per_call");
    for (int n : {10, 100, 1000, 10000}) {
        tree::Tree t;
        int hits = 0;
        for (int i = 0; i < n; ++i)
            t.addAction("/mix/p" + std::to_string(i), "i", [&](const auto &) { ++hits; return true; });
        const std::string path = "/mix/p5";
        const ValueList args{1};
        for (bool dispatch : {false, true}) {
            const auto before = allocations;
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < repetitions; ++i) {
                if (dispatch) t.apply(path, args);
                else t.write(path, args);
            }
            const auto elapsed = std::chrono::steady_clock::now() - start;
            std::printf("%d,%s,%.2f,%.4f\n", n, dispatch ? "apply" : "write",
                        std::chrono::duration<double, std::nano>(elapsed).count() / repetitions,
                        double(allocations - before) / repetitions);
        }
        if (hits != 2 * repetitions) return 1;
    }
}
