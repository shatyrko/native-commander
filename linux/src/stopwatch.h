#pragma once

#include <chrono>

class Stopwatch {
public:
    double milliseconds() const {
        const std::chrono::duration<double, std::milli> passed = Clock::now() - m_start;
        return passed.count();
    }

private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point m_start = Clock::now();
};
