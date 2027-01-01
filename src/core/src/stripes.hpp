#pragma once

#include <algorithm>
#include <thread>
#include <vector>

namespace os_shell::core {

// Runs work(from, to) over the rows. The helpers are gone when it returns.
template <class Work> void inStripes(int rows, bool parallel, const Work &work) {
    const int parts = parallel ? std::clamp(int(std::thread::hardware_concurrency()), 1, 4) : 1;
    std::vector<std::jthread> helpers;
    for (int part = 1; part < parts; ++part) helpers.emplace_back(work, rows * part / parts, rows * (part + 1) / parts);
    work(0, rows / parts);
}

} // namespace os_shell::core
