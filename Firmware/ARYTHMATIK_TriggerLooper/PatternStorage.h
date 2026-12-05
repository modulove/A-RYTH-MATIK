#pragma once

#include "RatchetGrid.h"

class PatternStorage {
 public:
  uint8_t load(TriggerLooper::Pattern& pattern, RatchetGrid& ratchets, uint8_t bank = 0);
  void save(const TriggerLooper::Pattern& pattern, const RatchetGrid& ratchets, uint8_t bank = 0,
            uint8_t length = TriggerLooper::DefaultLength);
  bool needsMigration(uint8_t bank) const;
  static bool loadEncoderReversed();
  static void saveEncoderReversed(bool reversed);

 private:
  static constexpr uint8_t NoSlot = 2;
  uint8_t activeSlot[2] = {NoSlot, NoSlot};
  uint8_t generation[2] = {};
  uint8_t migrationMask = 0;
};
