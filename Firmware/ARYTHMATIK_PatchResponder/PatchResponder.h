// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#pragma once

#include <stdint.h>

class PatchResponder {
 public:
  enum class State : uint8_t { Idle, WaitLow, WaitReturn, Guard, Missing, HeldHigh, Recover };
  static constexpr uint8_t stepCount = 4;
  static constexpr uint8_t finishMask = 1U << 5;

  State state() const { return state_; }
  uint8_t step() const { return step_; }
  uint8_t outputs() const { return stepOutputs_ | finishOutput_; }

  void onClock(uint32_t now, bool returnHigh) {
    if (state_ != State::Idle) {
      return;
    }
    step_ = 1;
    if (returnHigh) {
      state_ = State::WaitLow;
      stateSince_ = now;
    } else {
      sendStep(now);
    }
  }

  void onReturn(uint32_t now) {
    if (state_ != State::WaitReturn) {
      return;
    }
    if (now - stateSince_ >= timeoutUs) {
      state_ = State::Missing;
      return;
    }
    state_ = State::Guard;
    stateSince_ = now;
    if (step_ == stepCount) {
      finishOutput_ = finishMask;
      finishSince_ = now;
    }
  }

  void acknowledge(bool returnHigh) {
    if (state_ == State::Missing || state_ == State::HeldHigh) {
      if (returnHigh) {
        state_ = State::Recover;
      } else {
        reset();
      }
    }
  }

  void update(uint32_t now, bool returnHigh) {
    if (stepOutputs_ && now - stepSince_ >= pulseUs) {
      stepOutputs_ = 0;
    }
    if (finishOutput_ && now - finishSince_ >= pulseUs) {
      finishOutput_ = 0;
    }

    const uint32_t elapsed = now - stateSince_;
    switch (state_) {
      case State::WaitLow:
      case State::Guard:
        if (elapsed >= timeoutUs) {
          state_ = State::HeldHigh;
        } else if (!returnHigh) {
          if (state_ == State::WaitLow) {
            sendStep(now);
          } else if (elapsed >= guardUs) {
            if (step_ == stepCount) {
              reset();
            } else {
              ++step_;
              sendStep(now);
            }
          }
        }
        break;
      case State::WaitReturn:
        if (elapsed >= timeoutUs) {
          state_ = State::Missing;
        }
        break;
      case State::Recover:
        if (!returnHigh) {
          reset();
        }
        break;
      default:
        break;
    }
  }

 private:
  static constexpr uint32_t pulseUs = 5000;
  static constexpr uint32_t guardUs = 10000;
  static constexpr uint32_t timeoutUs = 2000000;

  State state_ = State::Idle;
  uint8_t step_ = 0;
  uint8_t stepOutputs_ = 0;
  uint8_t finishOutput_ = 0;
  uint32_t stateSince_ = 0;
  uint32_t stepSince_ = 0;
  uint32_t finishSince_ = 0;

  void sendStep(uint32_t now) {
    stepOutputs_ = 1U | (1U << step_);
    stepSince_ = now;
    stateSince_ = now;
    state_ = State::WaitReturn;
  }

  void reset() {
    step_ = 0;
    state_ = State::Idle;
  }
};
