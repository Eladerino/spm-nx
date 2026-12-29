#pragma once

#include <chrono>
#include <optional>

// The host output stream can die quietly while the game sits in the background: the system
// disconnects the phone's low-latency stream during a long sleep, and the restart on coming
// back can fail without anything flagging the device for recovery. The game keeps producing
// samples, but the stream's queue stops draining, so the output queue stays over its limit
// and every block is dropped. A queue that stays full is normal for a moment (a route change,
// a hitch); one that stays full is a dead stream, and the only cure is to reopen it. Pure, so
// tools/tests/audio_stall_test.cpp can check it.
namespace audio_stall {

using Clock = std::chrono::steady_clock;

// How long the output queue must stay over its limit before the stream counts as dead. A
// healthy device drains the 120 ms queue in well under this; a paused-in-background device
// never reaches this code at all, because the game produces nothing while it is stopped.
inline constexpr std::chrono::milliseconds kStallLimit{2000};

// After a reopen, at least this long before another one, so a route that stays dead is
// retried on a slow beat instead of churning streams.
inline constexpr std::chrono::milliseconds kReopenCooldown{10000};

class StallWatch {
public:
    // Feed every output-queue check with whether the queue is over its limit. Returns true
    // exactly when the stream should be reopened: the queue has been over the limit
    // continuously for kStallLimit, and the last reopen is at least kReopenCooldown ago.
    bool Observe(bool overLimit, Clock::time_point now) {
        if (!overLimit) {
            m_stallStart.reset();
            return false;
        }
        if (!m_stallStart) {
            m_stallStart = now;
            return false;
        }
        if (now - *m_stallStart < kStallLimit) {
            return false;
        }
        if (m_lastReopen && now - *m_lastReopen < kReopenCooldown) {
            return false;
        }
        m_lastReopen = now;
        m_stallStart.reset();
        return true;
    }

    // Back to a clean slate, e.g. when the backend is shut down.
    void Reset() {
        m_stallStart.reset();
        m_lastReopen.reset();
    }

private:
    std::optional<Clock::time_point> m_stallStart;
    std::optional<Clock::time_point> m_lastReopen;
};

} // namespace audio_stall
