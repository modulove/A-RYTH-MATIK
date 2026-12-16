/**
 * @file LGT8F_Compat.h
 * @brief One firmware for Arduino Nano (ATmega328P) and LGT8F328P Nano boards.
 *
 * Include this instead of <EEPROM.h>, as the FIRST include of the sketch (before
 * any library header that includes <EEPROM.h>, e.g. libmodulove's arythmatik.h).
 *
 * Built for "Arduino Nano", the chip is detected before main() runs, and nothing is
 * written to a register unless the chip is known:
 * - ATmega (signature 0x1E ..): nothing is changed, the real EEPROM is used.
 * - LGT8F328P, proven by its flash mirror at data address 0x4000: the clock is set to the
 *   16 MHz the build expects (the bootloader starts the sketch with reset defaults). The
 *   emulated EEPROM (1 KB, in flash 0x7800-0x7FFF) is switched on only where no bootloader
 *   can live in that area: the reset vector enters the LGT bootloader at 0x7400 and that
 *   bootloader switches the same 1 KB EEPROM on itself, or there is no bootloader at all.
 * - Anything else: nothing is changed, settings are not saved (chipSettingsSaved() false).
 * Built with the lgt8fx core (Board "LGT8F328"), the core sets the clock
 * (32 MHz by default) and only the EEPROM is switched on here.
 *
 * EEPROM is a drop-in replacement for the Arduino EEPROM object
 * (read, write, update, get, put, length). 1020 bytes are usable on the
 * LGT8F (the last 4 hold flags). When settings can't be saved, length() is 0, read()
 * returns 0xFF and writes are dropped. Its EEPROM lives in flash: every write
 * operation is a page swap that FREEZES the whole chip (CPU, timers,
 * interrupts) for ~46 ms (measured on an LGT8F328P, 2026-11-17).
 * - write()/update() write one byte = one page swap, only if the byte changed.
 * - put() writes the whole object as one block (continuous 32-bit "SWM"
 *   mode, normally one page swap). Save several bytes with put(),
 *   never with a loop of update() calls.
 *
 * Keep the program below 29,696 bytes: the LGT8F bootloader starts at 0x7400.
 */
#pragma once

// This header provides the EEPROM object. Arduino's EEPROM.h (AVR core and lgt8fx
// core both use the include guard EEPROM_h) must not be included as well.
#ifdef EEPROM_h
#error "Include LGT8F_Compat.h before <EEPROM.h> and before headers that include it"
#endif
#define EEPROM_h

#include <Arduino.h>
#include <avr/boot.h>
#include <avr/eeprom.h>

// LGT8F registers (reserved addresses on the ATmega328P, only touched on an LGT8F)
#define LGT_ECCR _SFR_IO8(0x36)   // E2PROM control
#define LGT_E2PD1 _SFR_IO8(0x3A)  // E2PROM data bytes 1..3 for 32-bit writes (byte 0 = EEDR)
#define LGT_E2PD2 _SFR_IO8(0x37)
#define LGT_E2PD3 _SFR_IO8(0x3C)
#define LGT_GUID _SFR_MEM8(0xF3)  // 32-bit unique ID, 0xF3..0xF6
#define LGT_EEPROM_SIZE 1020

#define CHIP_ATMEGA 0
#define CHIP_LGT 1
#define CHIP_UNKNOWN 2
#define STORE_EEPROM 0  // ATmega EEPROM
#define STORE_LGT 1     // LGT8F: 1 KB EEPROM emulated in flash 0x7800-0x7FFF
#define STORE_NONE 2    // not saved

#if defined(__LGT8F__)
#define CHIP_KIND CHIP_LGT  // built with the lgt8fx core
#define CHIP_STORE STORE_LGT
#else
// Set in .init3, before .bss is cleared, so they must live in .noinit.
static uint8_t chipKind __attribute__((section(".noinit")));
static uint8_t chipStore __attribute__((section(".noinit")));
#define CHIP_KIND chipKind
#define CHIP_STORE chipStore

// The LGT8F maps the flash into data space at 0x4000. On an ATmega nothing is there.
static bool lgtFlashMirror() {
  for (uint8_t a = 0; a < 16; a++) {
    if (*(volatile const uint8_t *)(0x4000 + a) != pgm_read_byte(a)) return false;
  }
  return true;
}

extern "C" void __init(void);  // program start (avr-libc), the target of an unpatched reset vector

// The emulated EEPROM page-swaps flash 0x7800-0x7FFF, so it may only be switched on where no
// bootloader can live there: the reset vector starts this program directly (no bootloader),
// or it enters the LGT bootloader at 0x7400, which switches the same 1 KB EEPROM on itself
// (ldi rX, 0x4C ; out ECCR, rX) and so keeps out of that area.
static bool lgtStoreSafe() {
  if (pgm_read_word(0) != 0x940C) return false;  // no jmp at the reset vector
  uint16_t k = pgm_read_word(2);
  if (k == (uint16_t)&__init) return true;
  if (k != 0x7400 / 2) return false;
  for (uint16_t a = 0x7400; a < 0x77FC; a += 2) {
    uint16_t w = pgm_read_word(a);
    if ((w & 0xFF0F) == 0xE40C && pgm_read_word(a + 2) == (0xBF06 | (w & 0x00F0))) return true;
  }
  return false;
}
#endif
#define IS_LGT (CHIP_KIND == CHIP_LGT)

static void __attribute__((noinline)) chipInit() {
#if !defined(__LGT8F__)
  chipKind = CHIP_ATMEGA;
  chipStore = STORE_EEPROM;
  // Every ATmega returns its signature for this read (328P 1E 95 0F, 328PB 1E 95 16, ...).
  // The LGT8F has no signature row: the same LPM reads flash byte 0, 0x0C of a jmp.
  if (boot_signature_byte_get(0x0000) == 0x1E) return;
  chipKind = CHIP_UNKNOWN;
  chipStore = STORE_NONE;
  if (!lgtFlashMirror()) return;  // not proven to be an LGT8F: change nothing
  chipKind = CHIP_LGT;
  // Internal 32 MHz RC divided by 2 = the 16 MHz this build was compiled for.
  CLKPR = 0x80;
  CLKPR = 0x01;
  // ECCR holds its reset value 0x0C (or 0x4C when a bootloader set it): no other EEPROM size
  // is preset, and the bootloader layout allows the 1 KB EEPROM.
  uint8_t e = LGT_ECCR;
  if ((e != 0x0C && e != 0x4C) || !lgtStoreSafe()) return;
  chipStore = STORE_LGT;
#endif
  // 1 KB emulated EEPROM, the same setting the LGT bootloader and core use.
  LGT_ECCR = 0x80;
  LGT_ECCR = 0x4C;
}

// Runs from .init3 (stack set up, interrupts off), before global constructors and init().
static void __attribute__((naked, used, section(".init3"))) chipInitHook() {
  chipInit();
}

static inline const __FlashStringHelper *chipName() {
  return IS_LGT ? F("LGT8F328P") : CHIP_KIND == CHIP_ATMEGA ? F("ATmega328P") : F("unknown");
}

// false: settings are lost at power-off (unknown chip or LGT8F bootloader layout).
static inline bool chipSettingsSaved() {
  return CHIP_STORE != STORE_NONE;
}

// LGT8F unique ID, 0 on the ATmega328P.
static inline uint32_t chipUniqueId() {
  uint32_t id = 0;
  if (IS_LGT) {
    for (uint8_t i = 0; i < 4; i++) id |= (uint32_t)(&LGT_GUID)[i] << (8 * i);
  }
  return id;
}

// Seed for randomSeed(): noise from A6/A7 (not used on the A-RYTH-MATIK),
// the start-up time and, on the LGT8F, the unique ID.
static inline uint32_t chipRandomSeed() {
  return analogRead(A6) ^ ((uint32_t)analogRead(A7) << 10) ^ micros() ^ chipUniqueId();
}

struct ChipEEPROM {
  uint16_t length() {
    return CHIP_STORE == STORE_LGT ? LGT_EEPROM_SIZE : CHIP_STORE == STORE_EEPROM ? E2END + 1 : 0;
  }

  __attribute__((noinline)) uint8_t read(int addr) {
    if (CHIP_STORE == STORE_EEPROM) return eeprom_read_byte((const uint8_t *)addr);
    if (CHIP_STORE != STORE_LGT || (uint16_t)addr >= LGT_EEPROM_SIZE) return 0xFF;
    EEARL = addr & 0xFF;
    EEARH = addr >> 8;
    EECR |= (1 << EERE);
    __asm__ __volatile__("nop\n\tnop");  // LGT8F needs two cycles before EEDR is valid
    return EEDR;
  }

  void update(int addr, uint8_t value) {
    if (CHIP_STORE == STORE_NONE || read(addr) == value) return;
    if (CHIP_STORE == STORE_EEPROM) {
      eeprom_write_byte((uint8_t *)addr, value);
      return;
    }
    if ((uint16_t)addr >= LGT_EEPROM_SIZE) return;  // would overwrite the page flags
    EEARL = addr & 0xFF;
    EEARH = addr >> 8;
    EEDR = value;
    uint8_t sreg = SREG;
    cli();
    EECR = 0x04;  // EEMPE
    EECR = 0x02;  // EEPE
    SREG = sreg;
  }

  void write(int addr, uint8_t value) {
    update(addr, value);
  }

  template<typename T> T &get(int addr, T &value) {
    uint8_t *p = (uint8_t *)&value;
    for (uint16_t i = 0; i < sizeof(T); i++) p[i] = read(addr + i);
    return value;
  }

  template<typename T> const T &put(int addr, const T &value) {
    const uint8_t *p = (const uint8_t *)&value;
    if (CHIP_STORE == STORE_LGT) {
      lgtWriteBlock(addr, p, sizeof(T));
    } else if (CHIP_STORE == STORE_EEPROM) {
      for (uint16_t i = 0; i < sizeof(T); i++) update(addr + i, p[i]);
    }
    return value;
  }

  // LGT8F: write [addr, addr + len) as bursts of 32-bit words in continuous write
  // mode (SWM), one page swap per burst. The first and last word keep their bytes
  // outside the range. Same register sequence as lgt_eeprom_writeSWM() (lgt8fx core).
  // Measured 2026-11-17: a burst of 2+ words that STARTS with an all-0xFF word hangs
  // the chip (0xFF words alone, in the middle or at the end are fine), so such a
  // word is written on its own first.
  void lgtWriteBlock(uint16_t addr, const uint8_t *src, uint16_t len) {
    static const uint8_t dataReg[4] PROGMEM = { 0x40, 0x5A, 0x57, 0x5C };  // EEDR, E2PD1..3
    uint16_t end = addr + len;
    if (end > LGT_EEPROM_SIZE) return;
    uint16_t i = 0;
    while (i < len && read(addr + i) == src[i]) i++;
    if (i == len) return;  // nothing changed
    uint16_t a0 = addr & ~3u;
    uint16_t a1 = (end + 3) & ~3u;
    uint8_t edge[8];  // current bytes of the first and the last word
    for (i = 0; i < 4; i++) {
      edge[i] = read(a0 + i);
      edge[4 + i] = read(a1 - 4 + i);
    }
    auto byteAt = [&](uint16_t a) -> uint8_t {
      return (a < addr) ? edge[a - a0] : (a >= end) ? edge[a - a1 + 8] : src[a - addr];
    };
    uint16_t a = a0;
    while (a < a1) {
      uint16_t stop = a1;
      if ((byteAt(a) & byteAt(a + 1) & byteAt(a + 2) & byteAt(a + 3)) == 0xFF) stop = a + 4;
      LGT_ECCR |= 0x20;  // reset the E2PROM controller
      LGT_ECCR = 0x80;   // continuous write mode (SWM) on
      LGT_ECCR |= 0x10;
      EEARH = a >> 8;
      EEARL = a & 0xFF;
      for (; a < stop; a++) {
        _MMIO_BYTE(pgm_read_byte(&dataReg[a & 3])) = byteAt(a);
        if ((a & 3) == 3) {
          if (a == stop - 1) {  // SWM off before the last word
            LGT_ECCR = 0x80;
            LGT_ECCR &= 0xEF;
          }
          uint8_t sreg = SREG;
          cli();
          EECR = 0x44;
          EECR = 0x42;
          SREG = sreg;
        }
      }
    }
  }
};

static ChipEEPROM EEPROM __attribute__((unused));

// ---------- I2C bus guard (all firmware, Nano and LGT8F) ----------
// The Arduino Wire library waits forever when the display bus is stuck (a display that browns
// out, or a reset in the middle of a transfer leaves the display holding SDA low). That froze
// the whole module. i2cGuardBegin() frees a stuck bus and makes every I2C call give up after
// 25 ms; call it before the first display call (before hw.Init() / display.begin()).
// i2cGuardShow(display) sends a frame; after a timeout it frees the bus, re-initialises the
// display and pauses display updates for 1 s, so the rest of the firmware keeps running.
#include <Wire.h>
// SDA = A4 = PC4, SCL = A5 = PC5 on both chips. Single-bit port writes only (sbi/cbi), so LED
// pins on the same port changed by interrupts are never disturbed.
static void __attribute__((unused)) i2cGuardBegin() {
  TWCR = 0;
  DDRC &= ~(1 << 4);  // inputs with pull-ups
  DDRC &= ~(1 << 5);
  PORTC |= (1 << 4);
  PORTC |= (1 << 5);
  delayMicroseconds(10);
  for (uint8_t i = 0; i < 18 && !(PINC & (1 << 4)); i++) {  // clock out a half-sent byte
    PORTC &= ~(1 << 5);
    DDRC |= (1 << 5);  // SCL low
    delayMicroseconds(5);
    DDRC &= ~(1 << 5);
    PORTC |= (1 << 5);  // SCL released
    delayMicroseconds(5);
  }
  PORTC &= ~(1 << 4);
  DDRC |= (1 << 4);  // SDA low ...
  delayMicroseconds(5);
  DDRC &= ~(1 << 4);
  PORTC |= (1 << 4);  // ... and released while SCL is high: STOP
  Wire.setWireTimeout(25000, true);
}
static inline bool __attribute__((unused)) i2cGuardTimedOut() {
  if (!Wire.getWireTimeoutFlag()) return false;
  Wire.clearWireTimeoutFlag();
  return true;
}
// 1 s display pause after a timeout. Unsigned time difference: safe across the millis() wrap
// (49.7 days) and at any uptime.
static bool i2cGuardHold __attribute__((unused));
static uint32_t i2cGuardHoldStart __attribute__((unused));
static inline void __attribute__((unused)) i2cGuardPause() {
  i2cGuardHold = true;
  i2cGuardHoldStart = millis();
}
static inline bool __attribute__((unused)) i2cGuardPaused() {
  if (i2cGuardHold && millis() - i2cGuardHoldStart >= 1000) i2cGuardHold = false;
  return i2cGuardHold;
}
// D = Adafruit_SSD1306 (anything with display() and begin(vcc, address)), 0x3C. Returns false
// when the frame was skipped or failed. Re-init keeps the frame buffer (begin() doesn't
// allocate it again).
template<class D> static bool __attribute__((unused)) i2cGuardShow(D &d) {
  if (i2cGuardPaused()) return false;
  d.display();
  if (!i2cGuardTimedOut()) return true;
  i2cGuardBegin();
  d.begin(0x02 /* SSD1306_SWITCHCAPVCC */, 0x3C);
  i2cGuardTimedOut();
  i2cGuardPause();
  return false;
}
