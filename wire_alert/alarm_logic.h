// The decision rules, kept apart from the hardware code so they are easy to
// read, explain and test.
#pragma once
#include <stdint.h>

enum Level : uint8_t { SAFE = 0, WARNING = 1, FAULT = 2, DANGER = 3 };

// Watches one measurement (temperature or current).
// - The level goes UP only after the value stays high for HOLD_MS, so a short
//   spike (such as a motor starting) does not set off the alarm.
// - The level comes DOWN only after the value drops a little below the limit,
//   so the alarm does not flicker on and off right at the limit.
class Channel {
 public:
  static const uint32_t HOLD_MS = 3000;

  Level update(float value, float warnAt, float dangerAt, float margin, uint32_t now) {
    // Coming down.
    if (level_ == DANGER && value < dangerAt - margin) level_ = WARNING;
    if (level_ == WARNING && value < warnAt - margin) level_ = SAFE;

    // Going up: each limit has its own timer.
    bool warnHeld = held(value >= warnAt, warnTiming_, warnSince_, now);
    bool dangerHeld = held(value >= dangerAt, dangerTiming_, dangerSince_, now);
    if (dangerHeld) level_ = DANGER;
    else if (warnHeld && level_ == SAFE) level_ = WARNING;
    return level_;
  }

  // If a sensor stops answering we simply don't call update(), so a DANGER
  // that was already sounding stays on instead of quietly going away.
  Level level() const { return level_; }
  void reset() { level_ = SAFE; warnTiming_ = dangerTiming_ = false; }

 private:
  static bool held(bool high, bool &timing, uint32_t &since, uint32_t now) {
    if (!high) { timing = false; return false; }
    if (!timing) { timing = true; since = now; }
    return now - since >= HOLD_MS;
  }

  Level level_ = SAFE;
  bool warnTiming_ = false, dangerTiming_ = false;
  uint32_t warnSince_ = 0, dangerSince_ = 0;
};

inline Level worst(Level a, Level b) { return a > b ? a : b; }

// Mute silences the sound for a while. The lights and screen stay on, and the
// sound comes back if things get worse or if the time runs out.
class Mute {
 public:
  static const uint32_t MUTE_MS = 120000;  // 2 minutes

  void press(Level current, uint32_t now) {
    if (current == SAFE) return;
    on_ = true; at_ = current; since_ = now;
  }
  bool active(Level current, uint32_t now) {
    if (on_ && (current == SAFE || current > at_ || now - since_ >= MUTE_MS)) on_ = false;
    return on_;
  }

 private:
  bool on_ = false;
  Level at_ = SAFE;
  uint32_t since_ = 0;
};
