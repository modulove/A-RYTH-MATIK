#include "PatternStorage.h"

#include <EEPROM.h>
#include <avr/eeprom.h>
#include <util/crc16.h>

namespace {
constexpr uint8_t notesOnlyMarker = 0xA1;
constexpr uint8_t oldRatchetMarker = 0xA2;
constexpr uint8_t validMarker = 0xA3;
constexpr uint8_t oldLength = 16;
constexpr uint8_t notesOnlySize = 1 + 2 * TriggerLooper::TrackCount;
constexpr uint8_t oldRatchetSize = notesOnlySize + TriggerLooper::TrackCount * oldLength;
constexpr uint16_t payloadSize = 2 + sizeof(TriggerLooper::Pattern) + sizeof(RatchetGrid::data);
constexpr uint16_t slotSize = payloadSize + 3;
constexpr uint8_t encoderNormalValue = 0x5A;
constexpr uint8_t encoderReversedValue = 0xA5;
constexpr uint8_t noSlot = 2;

struct Records {
  int address[2];
  uint16_t size;
  uint8_t marker;
};

Records notesOnlyRecords() {
  const int second = EEPROM.length() - (notesOnlySize + 3);
  return {{second - (notesOnlySize + 3), second}, notesOnlySize, notesOnlyMarker};
}

Records oldRatchetRecords(uint8_t bank) {
  const int stride = oldRatchetSize + 3;
  const int first = notesOnlyRecords().address[0] - (1 + bank) * 2 * stride;
  return {{first, first + stride}, oldRatchetSize, oldRatchetMarker};
}

int encoderDirectionAddress() {
  return oldRatchetRecords(1).address[0] - 1;
}

Records recordsFor(uint8_t bank) {
  // Both first slots fit below the old data, so migration can commit both banks
  // before ever using a second slot that overlaps the previous layout.
  const int first = encoderDirectionAddress() - (2 - bank) * slotSize;
  const int second = oldRatchetRecords(bank ^ 1).address[0];
  return {{first, second}, payloadSize, validMarker};
}

bool validRecord(int address, uint8_t marker, uint16_t size) {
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

uint8_t latestSlot(const Records& records) {
  const bool firstValid = validRecord(records.address[0], records.marker, records.size);
  const bool secondValid = validRecord(records.address[1], records.marker, records.size);
  if (secondValid && (!firstValid ||
      uint8_t(EEPROM.read(records.address[1] + 1) - EEPROM.read(records.address[0] + 1)) == 1)) {
    return 1;
  }
  return firstValid ? 0 : noSlot;
}

int readNotes(int address, uint8_t bytesPerTrack, TriggerLooper::Pattern& pattern) {
  for (auto& track : pattern) {
    track = 0;
    for (uint8_t byte = 0; byte < bytesPerTrack; ++byte) {
      track |= TriggerLooper::Steps(EEPROM.read(address++)) << (8 * byte);
    }
  }
  return address;
}

void readRatchets(int address, uint8_t storedLength, RatchetGrid& ratchets) {
  for (auto& track : ratchets.data) {
    for (uint8_t step = 0; step < storedLength; ++step) {
      track[step] = ~EEPROM.read(address++);
    }
  }
}

void writePayloadByte(int& address, uint16_t& crc, uint8_t byte) {
  EEPROM.update(address++, byte);
  crc = _crc16_update(crc, byte);
}
}  // namespace

bool PatternStorage::loadEncoderReversed() {
  return EEPROM.read(encoderDirectionAddress()) == encoderReversedValue;
}

void PatternStorage::saveEncoderReversed(bool reversed) {
  EEPROM.update(encoderDirectionAddress(), reversed ? encoderReversedValue : encoderNormalValue);
  eeprom_busy_wait();
}

uint8_t PatternStorage::load(TriggerLooper::Pattern& pattern, RatchetGrid& ratchets, uint8_t bank) {
  migrationMask &= ~(uint8_t(1) << bank);
  const Records records = recordsFor(bank);
  activeSlot[bank] = latestSlot(records);
  if (activeSlot[bank] != noSlot) {
    int address = records.address[activeSlot[bank]] + 1;
    generation[bank] = EEPROM.read(address++);
    const uint8_t length = EEPROM.read(address++);
    address = readNotes(address, sizeof(TriggerLooper::Steps), pattern);
    readRatchets(address, TriggerLooper::StepCount, ratchets);
    return length >= 1 && length <= TriggerLooper::StepCount ? length : TriggerLooper::DefaultLength;
  }

  for (auto& track : ratchets.data) {
    for (uint8_t& step : track) {
      step = 0;
    }
  }

  const Records old = oldRatchetRecords(bank);
  const uint8_t oldSlot = latestSlot(old);
  if (oldSlot != noSlot) {
    const int address = readNotes(old.address[oldSlot] + 2, 2, pattern);
    readRatchets(address, oldLength, ratchets);
    migrationMask |= uint8_t(1) << bank;
    return oldLength;
  }
  if (bank == 0) {
    const Records legacy = notesOnlyRecords();
    const uint8_t legacySlot = latestSlot(legacy);
    if (legacySlot != noSlot) {
      readNotes(legacy.address[legacySlot] + 2, 2, pattern);
      migrationMask |= uint8_t(1) << bank;
      return oldLength;
    }
  }
  for (auto& track : pattern) {
    track = 0;
  }
  return TriggerLooper::DefaultLength;
}

bool PatternStorage::needsMigration(uint8_t bank) const {
  return migrationMask & (uint8_t(1) << bank);
}

void PatternStorage::save(const TriggerLooper::Pattern& pattern, const RatchetGrid& ratchets,
                          uint8_t bank, uint8_t length) {
  const uint8_t slot = activeSlot[bank] == 0 ? 1 : 0;
  const int address = recordsFor(bank).address[slot];
  const uint8_t nextGeneration = generation[bank] + 1;
  uint16_t crc = 0xFFFF;
  int nextAddress = address + 1;

  // Leave the previous slot valid. Commit the new slot after writing its data.
  EEPROM.update(address, 0);
  writePayloadByte(nextAddress, crc, nextGeneration);
  writePayloadByte(nextAddress, crc, length);
  for (auto track : pattern) {
    for (uint8_t byte = 0; byte < sizeof track; ++byte) {
      writePayloadByte(nextAddress, crc, uint8_t(track));
      track >>= 8;
    }
  }
  for (const auto& track : ratchets.data) {
    for (uint8_t step : track) {
      // Default settings match blank EEPROM, so update() can skip those bytes.
      writePayloadByte(nextAddress, crc, ~step);
    }
  }
  EEPROM.update(nextAddress, uint8_t(crc));
  EEPROM.update(nextAddress + 1, uint8_t(crc >> 8));
  EEPROM.update(address, validMarker);
  eeprom_busy_wait();
  activeSlot[bank] = slot;
  generation[bank] = nextGeneration;
  migrationMask &= ~(uint8_t(1) << bank);
}
