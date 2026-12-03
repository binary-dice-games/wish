// MIT License © 2026 Binary Dice Games
/**
 * @file test_frame_pacer.cpp
 * @brief frame_pacer scheduling, driven by made-up time points.
 */
#include <context/frame_pacer.hpp>

#include <gtest/gtest.h>

#include <chrono>

namespace {

using bdg::wish::frame_pacer;
using std::chrono::microseconds;
using std::chrono::milliseconds;

constexpr microseconds kPeriod{10000};
constexpr milliseconds kPoll{5};

frame_pacer::clock::time_point at(int us) {
  return frame_pacer::clock::time_point{microseconds{us}};
}

TEST(FramePacer, LateWakeUpDoesNotDelayLaterSlots) {
  frame_pacer p;
  p.advance(at(100000), kPeriod);
  EXPECT_FALSE(p.due(at(109999)));
  EXPECT_TRUE(p.due(at(110000)));
  p.advance(at(111500), kPeriod); // 1.5 ms late
  EXPECT_FALSE(p.due(at(119999)));
  EXPECT_TRUE(p.due(at(120000)));
}

TEST(FramePacer, MissedSlotsAreNotReplayed) {
  frame_pacer p;
  p.advance(at(100000), kPeriod);
  p.advance(at(157000), kPeriod);
  EXPECT_FALSE(p.due(at(159999)));
  EXPECT_TRUE(p.due(at(160000)));
}

TEST(FramePacer, PollingLoopReachesTheTargetRate) {
  frame_pacer p;
  int events = 0;
  auto now = at(0);
  while (now < at(1000000)) {
    if (p.due(now)) {
      p.advance(now, kPeriod);
      ++events;
    }
    // Every sleep overshoots by 0.7 ms.
    now = p.wake_time(now, kPoll, true) + microseconds{700};
  }
  EXPECT_EQ(events, 100);
}

TEST(FramePacer, WakeTimeIsBoundedByPollIntervalAndSlot) {
  frame_pacer p;
  p.advance(at(100000), kPeriod);
  EXPECT_EQ(p.wake_time(at(101000), kPoll, true), at(106000));
  EXPECT_EQ(p.wake_time(at(108000), kPoll, false), at(110000));
  EXPECT_EQ(p.wake_time(at(112000), kPoll, true), at(112000));
  EXPECT_EQ(p.wake_time(at(112000), kPoll, false), at(117000));
}

TEST(FramePacer, SpacedMeasuresFromTheLastAdvance) {
  frame_pacer p;
  p.advance(at(109900), kPeriod);
  EXPECT_FALSE(p.spaced(at(118000), milliseconds{9}));
  EXPECT_TRUE(p.spaced(at(119000), milliseconds{9}));
}

} // namespace
