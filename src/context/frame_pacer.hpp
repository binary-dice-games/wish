// MIT License © 2026 Binary Dice Games
/**
 * @file frame_pacer.hpp
 * @brief Fixed-rate scheduling for the render loops of wish::server and
 *        wish::standalone.
 */
#pragma once

#include <algorithm>
#include <chrono>

namespace bdg::wish {

/**
 * @brief Allows one event (a frame, a tick) per slot of a fixed time grid.
 *
 * Slots are multiples of the period since the clock's epoch, not offsets from
 * the previous event. A late wake-up therefore does not delay later events
 * (no accumulated drift), missed slots are skipped rather than replayed, and
 * pacers with the same period stay in phase. Not thread-safe.
 */
class frame_pacer {
 public:
  using clock = std::chrono::steady_clock;

  /// @return whether the slot following the last advance() has started.
  bool due(clock::time_point now) const noexcept {
    return now >= next_;
  }

  /**
   * @brief Minimum-spacing test, for loops that cannot choose when they wake
   *        (a host-driven frame callback). Grid slots would drop callbacks
   *        that jitter around a slot boundary.
   * @return whether at least @p gap has passed since the last advance().
   */
  bool spaced(clock::time_point now, clock::duration gap) const noexcept {
    return now - last_ >= gap;
  }

  /// @brief Consumes the slot containing @p now.
  /// @param period Slot length; must be positive.
  void advance(clock::time_point now, clock::duration period) noexcept {
    last_ = now;
    next_ = now + (period - now.time_since_epoch() % period);
  }

  /**
   * @brief When a polling loop should wake up next.
   *
   * @param now       Current time.
   * @param max_sleep Longest time to stay asleep (input polling interval).
   * @param pending   An event is waiting for the next slot; if that slot has
   *                  already started, the result is @p now.
   * @return A time in [@p now, @p now + @p max_sleep].
   */
  clock::time_point wake_time(clock::time_point now, clock::duration max_sleep, bool pending) const noexcept {
    const auto latest = now + max_sleep;
    if (next_ > now)
      return std::min(next_, latest);
    return pending ? now : latest;
  }

 private:
  clock::time_point next_{};
  clock::time_point last_{};
};

} // namespace bdg::wish
