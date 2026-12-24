#pragma once

/**
 * @file HeliotisConnectionWatch.h
 * @brief Decides when a silent device is gone, without the vendor SDK.
 *
 * The C4Utility library has no event and no error code for a removed device; a
 * pulled cable only looks like silence. So the device is asked, reading only,
 * whether it is still there, and several checks in a row without an answer mean
 * that it is not.
 */

#include <chrono>
#include <functional>
#include <utility>

namespace heliotis::internal {

inline constexpr const char* kDeviceLostMessage =
    "The Heliotis device no longer answers. Check its network cable and power, then search for devices again.";

class ConnectionWatch {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::seconds kInterval{2};
    static constexpr int kMisses = 3;

    /**
     * @param answers Asks the device whether it is there, without writing anything.
     * @note A question that already fails now is never asked again: it cannot tell a
     *       lost device from a device that does not answer it at all.
     */
    ConnectionWatch(std::function<bool()> answers, const Clock::time_point now)
        : _answers(std::move(answers))
        , _nextCheck(now + kInterval)
    {
        if (_answers && !_answers()) _answers = nullptr;
    }

    /** A frame arrived or a capture ended normally, so the device is there. */
    void heard(const Clock::time_point now)
    {
        _misses = 0;
        _nextCheck = now + kInterval;
    }

    /** Call while nothing arrives. True once the device stopped answering. */
    [[nodiscard]] bool lost(const Clock::time_point now)
    {
        if (_answers && now >= _nextCheck) {
            _nextCheck = now + kInterval;
            _misses = _answers() ? 0 : _misses + 1;
        }
        return _misses >= kMisses;
    }

private:
    std::function<bool()> _answers;
    Clock::time_point _nextCheck;
    int _misses = 0;
};

} // namespace heliotis::internal
