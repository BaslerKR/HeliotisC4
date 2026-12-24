// The rule that decides when a silent device is gone, with a stand-in for the question to the device.

#include "Internal/HeliotisConnectionWatch.h"

#include <chrono>
#include <iostream>

namespace {

using heliotis::internal::ConnectionWatch;

bool check(const bool condition, const char* message)
{
    if (!condition) std::cerr << message << '\n';
    return condition;
}

} // namespace

int main()
{
    const auto start = ConnectionWatch::Clock::time_point{};
    const auto after = [start](const int intervals) { return start + ConnectionWatch::kInterval * intervals; };

    bool there = true;
    int asked = 0;
    const auto answers = [&there, &asked] {
        ++asked;
        return there;
    };

    ConnectionWatch watch(answers, start);
    if (!check(asked == 1, "the question is tried once at the start")) return 1;
    if (!check(!watch.lost(start) && asked == 1, "nothing is asked before the first interval")) return 1;
    for (int interval = 1; interval <= 10; ++interval) {
        if (!check(!watch.lost(after(interval)), "a device that answers is never lost")) return 1;
    }

    // One answer in between starts the count again.
    there = false;
    if (!check(!watch.lost(after(11)) && !watch.lost(after(12)), "two misses are not a loss")) return 1;
    there = true;
    if (!check(!watch.lost(after(13)), "an answer is not a loss")) return 1;
    there = false;
    if (!check(!watch.lost(after(14)) && !watch.lost(after(15)), "the count starts again")) return 1;
    // A frame does the same without asking.
    watch.heard(after(15));
    const int before = asked;
    if (!check(!watch.lost(after(15)) && asked == before, "a frame puts the next question off")) return 1;
    if (!check(!watch.lost(after(16)) && !watch.lost(after(17)), "two misses after a frame")) return 1;
    if (!check(watch.lost(after(18)), "three misses in a row are a loss")) return 1;

    // A device that never answers this question cannot be judged by it.
    there = false;
    asked = 0;
    ConnectionWatch mute(answers, start);
    for (int interval = 1; interval <= 10; ++interval) {
        if (!check(!mute.lost(after(interval)), "a question that fails at the start reports nothing")) return 1;
    }
    if (!check(asked == 1, "and it is not asked again")) return 1;
    return 0;
}
