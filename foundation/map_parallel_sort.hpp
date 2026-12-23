#pragma once
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <cstddef>
#include <iterator>

namespace rsr::map
{
// Sorts [first, last) into the order std::stable_sort gives, on the workers map_parallel_for admits. The range is cut
// into 1 run per worker, the runs are sorted side by side, then neighbouring runs are merged pair by pair, the pairs of
// a round side by side as well. The stable order is unique, so the result is the same for every worker count, and it
// equals the result of std::sort wherever no 2 elements compare equal. Unlike std::execution::par the work runs under
// the shared permit cap. The sort always completes: options.cancel is not observed, as a partly sorted range is of no
// use to the caller. Needs random access iterators; `less` is called from several threads at once.
template <class Iterator, class Less>
void map_parallel_sort(Iterator first, Iterator last, ParallelOptions options, Less less)
{
    const auto size = static_cast<std::size_t>(std::distance(first, last));
    options.cancel = nullptr;
    const std::size_t workers =
        options.workers ? std::min(options.workers, map_available_cpus()) : map_available_cpus();
    // A run of 1 element is sorted already, so every run holds 2 or more.
    const std::size_t runs = std::min(workers, size / 2);
    if (runs < 2)
    {
        std::stable_sort(first, last, less);
        return;
    }
    const std::size_t each = size / runs, longer = size % runs; // the first `longer` runs hold 1 element more
    const auto edge = [&](std::size_t run) {
        run = std::min(run, runs);
        return first + static_cast<std::ptrdiff_t>(run * each + std::min(run, longer));
    };
    map_parallel_for(runs, options, [&](std::size_t run) { std::stable_sort(edge(run), edge(run + 1), less); });
    for (std::size_t width = 1; width < runs; width *= 2)
        map_parallel_for((runs + width - 1) / (2 * width), options, [&](std::size_t pair) {
            const auto from = pair * 2 * width;
            std::inplace_merge(edge(from), edge(from + width), edge(from + 2 * width), less);
        });
}
}
