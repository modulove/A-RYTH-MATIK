// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#pragma once

// Pattern storage in EEPROM. Include after LGT8F_Compat.h (it provides EEPROM for both chips):
// this file holds the code too, so the sketch has one EEPROM object and one chip detection.
//
// Layout (fixed addresses, the same on the ATmega328P and the LGT8F328P; the module setup byte
// at 1000 stays free):
//   bank A: two slots at 101 and 544, bank B: two slots at 322 and 768, 221 bytes each:
//     marker 0xA3, generation, length, 6 x 32-bit steps, 6 x 32 ratchet bytes (inverted, so
//     blank EEPROM means no ratchet), CRC-16 of generation..ratchets.
//   A save writes the slot not in use, as one block: on the LGT8F328P a single flash page swap.
//   At power-up the newer valid slot of each bank wins, so a save cut short by a power loss
//   leaves the previous one.
// These are the addresses Trigger Looper v1.1 used on the Nano, so its saves load. Saves of
// v1.0 (16 steps, marker 0xA2, bank A at 768 and 880, bank B at 544 and 656) are read once and
// converted.

#include <util/crc16.h>

#include "RatchetGrid.h"

class PatternStorage {
 public:
  // Load a bank; returns its length. needsMigration() tells whether it came from a v1.0 save.
  uint8_t load(TriggerLooper::Pattern& pattern, RatchetGrid& ratchets, uint8_t bank);
  void save(const TriggerLooper::Pattern& pattern, const RatchetGrid& ratchets, uint8_t bank,
            uint8_t length);
  bool needsMigration(uint8_t bank) const {
    return migrationMask & (uint8_t(1) << bank);
  }

  static constexpr uint8_t ValidMarker = 0xA3;

  struct Record {
    uint8_t marker;
    uint8_t generation;
    uint8_t length;
    TriggerLooper::Steps notes[TriggerLooper::TrackCount];
    uint8_t ratchets[TriggerLooper::TrackCount][TriggerLooper::StepCount];  // inverted
    uint16_t crc;
  };

  // Copy a bank into a record for save(): plain copies, short enough for an atomic block. The
  // ratchets are still as in RAM; save() inverts them.
  static void fill(Record& record, const TriggerLooper::Pattern& pattern, const RatchetGrid& ratchets,
                   uint8_t length) {
    record.length = length;
    memcpy(record.notes, pattern, sizeof record.notes);
    memcpy(record.ratchets, ratchets.data, sizeof record.ratchets);
  }
  void save(Record& record, uint8_t bank);

 private:
  static constexpr uint8_t NoSlot = 2;
  static constexpr uint8_t OldMarker = 0xA2;
  static constexpr uint8_t OldLength = 16;
  static constexpr uint8_t OldSize = 1 + 2 * TriggerLooper::TrackCount + TriggerLooper::TrackCount * OldLength;
  static constexpr uint16_t PayloadSize = sizeof(Record) - 3;  // generation .. ratchets

  static int slotAddress(uint8_t bank, uint8_t slot) {
    return slot ? (bank ? 768 : 544) : (bank ? 322 : 101);
  }
  static int oldAddress(uint8_t bank, uint8_t slot) {
    return (bank ? 544 : 768) + (slot ? 112 : 0);
  }
  static bool validRecord(int address, uint8_t marker, uint16_t size);
  static uint8_t latestSlot(int first, int second, uint8_t marker, uint16_t size);

  uint8_t activeSlot[2] = {NoSlot, NoSlot};
  uint8_t generation[2] = {};
  uint8_t migrationMask = 0;
};

static_assert(sizeof(PatternStorage::Record) == 221, "the v1.1 save format has 221-byte slots");
static_assert(768 + sizeof(PatternStorage::Record) <= MS_ADDR && 880 + 112 <= MS_ADDR,
              "pattern saves must stay below the module setup byte");

bool PatternStorage::validRecord(int address, uint8_t marker, uint16_t size) {
  if (EEPROM.read(address) != marker) {
    return false;
  }
  uint16_t crc = 0xFFFF;
  for (uint16_t i = 1; i <= size; ++i) {
    crc = _crc16_update(crc, EEPROM.read(address + i));
  }
  const uint8_t low = EEPROM.read(address + 1 + size);
  const uint8_t high = EEPROM.read(address + 2 + size);
  return crc == (uint16_t(low) | (uint16_t(high) << 8));
}

uint8_t PatternStorage::latestSlot(int first, int second, uint8_t marker, uint16_t size) {
  const bool firstValid = validRecord(first, marker, size);
  const bool secondValid = validRecord(second, marker, size);
  if (secondValid && (!firstValid || uint8_t(EEPROM.read(second + 1) - EEPROM.read(first + 1)) == 1)) {
    return 1;
  }
  return firstValid ? 0 : NoSlot;
}

uint8_t PatternStorage::load(TriggerLooper::Pattern& pattern, RatchetGrid& ratchets, uint8_t bank) {
  migrationMask &= ~(uint8_t(1) << bank);
  activeSlot[bank] = latestSlot(slotAddress(bank, 0), slotAddress(bank, 1), ValidMarker, PayloadSize);
  if (activeSlot[bank] != NoSlot) {
    int address = slotAddress(bank, activeSlot[bank]) + 1;
    generation[bank] = EEPROM.read(address++);
    const uint8_t length = EEPROM.read(address++);
    for (auto& track : pattern) {
      EEPROM.get(address, track);
      address += sizeof track;
    }
    for (auto& track : ratchets.data) {
      for (uint8_t& step : track) {
        step = ~EEPROM.read(address++);
      }
    }
    return length >= 1 && length <= TriggerLooper::StepCount ? length : TriggerLooper::DefaultLength;
  }

  memset(ratchets.data, 0, sizeof ratchets.data);
  memset(pattern, 0, sizeof(TriggerLooper::Pattern));
  const uint8_t oldSlot = latestSlot(oldAddress(bank, 0), oldAddress(bank, 1), OldMarker, OldSize);
  if (oldSlot != NoSlot) {
    // v1.0: generation, 6 x 16-bit steps, 6 x 16 ratchet bytes (inverted)
    int address = oldAddress(bank, oldSlot) + 2;
    for (auto& track : pattern) {
      track = EEPROM.read(address) | (uint16_t(EEPROM.read(address + 1)) << 8);
      address += 2;
    }
    for (auto& track : ratchets.data) {
      for (uint8_t step = 0; step < OldLength; ++step) {
        track[step] = ~EEPROM.read(address++);
      }
    }
    migrationMask |= uint8_t(1) << bank;
    return OldLength;
  }
  return TriggerLooper::DefaultLength;
}

void PatternStorage::save(Record& record, uint8_t bank) {
  const uint8_t slot = activeSlot[bank] == 0 ? 1 : 0;
  record.marker = ValidMarker;
  record.generation = generation[bank] + 1;
  uint8_t* ratchet = &record.ratchets[0][0];
  for (uint16_t i = 0; i < sizeof record.ratchets; ++i) {
    ratchet[i] = ~ratchet[i];
  }
  uint16_t crc = 0xFFFF;
  const uint8_t* payload = &record.generation;
  for (uint16_t i = 0; i < PayloadSize; ++i) {
    crc = _crc16_update(crc, payload[i]);
  }
  record.crc = crc;
  // One block: on the LGT8F328P every EEPROM write stops the chip for one flash page swap
  // (about 46 ms), so the slot is written in one go. The CRC protects against a cut write.
  EEPROM.put(slotAddress(bank, slot), record);
  activeSlot[bank] = slot;
  generation[bank] = record.generation;
  migrationMask &= ~(uint8_t(1) << bank);
}

void PatternStorage::save(const TriggerLooper::Pattern& pattern, const RatchetGrid& ratchets,
                          uint8_t bank, uint8_t length) {
  Record record;
  fill(record, pattern, ratchets, length);
  save(record, bank);
}
