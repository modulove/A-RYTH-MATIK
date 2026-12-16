// ModuleSetup.h - module-wide setup of the A-RYTH-MATIK: encoder direction and panel orientation.
//
// One byte in EEPROM (address 1000) that every firmware reads at power-up. Flashing firmware does
// not change the EEPROM, so the module keeps its setup when another firmware is flashed.
// Hold the encoder button while switching the module on to change it; a setup screen opens
// before the firmware starts:
//   1/3 ENCODER  turn the knob clockwise: the screen finds out which encoder is fitted
//                (NORMAL or REVERSED)
//   2/3 PANEL    turn to switch NORMAL / UPSIDE DOWN. Upside down = the module is built for the
//                turned panel: display turned by 180 degrees, CLK and RST swapped, OUT1-3
//                swapped with OUT4-6 (with their LEDs)
//   3/3 SAVE     click: saved, the firmware starts with it (switching off before cancels)
// A click goes to the next page. Until a setup is saved, the build options ENCODER_REVERSED and
// ROTATE_PANEL give the start values.
//
// Every sketch folder carries an identical copy (an Arduino IDE sketch cannot share files with
// another one); the release workflow checks that all copies are the same. Include it after
// LGT8F_Compat.h (EEPROM and the display guard come from there).
//
// In a firmware:
//   uint8_t ms = moduleSetup(display);   // first in setup(), before the display is started
//   ms & MS_ENC    the encoder turns the other way: negate its increment
//   ms & MS_PANEL  upside down: display.setRotation(2); swap CLK and RST; output o is output
//                  (o + 3) % 6 of the normal panel, LEDs included (msOut(o) does that)
//   libModulove: set hw.config.RotatePanel = ms & MS_PANEL before hw.Init(). Its rotated pin
//   table puts OUT4 on D1 instead of D5: after hw.Init() call msFixLibOut4(hw, ms).
#pragma once
#include <Arduino.h>

#define MS_ADDR 1000   // EEPROM byte; free in every A-RYTH-MATIK firmware (LGT8F328P: 1020 bytes)
#define MS_TAG 0xB4    // upper 6 bits mark a saved setup (an erased EEPROM reads 0xFF)
#define MS_ENC 0x01    // encoder reversed
#define MS_PANEL 0x02  // panel upside down
#define MS_PIN_A 2     // encoder A: turning clockwise, a normal module's A goes low first
#define MS_PIN_B 3     // encoder B
#define MS_PIN_SW 12   // encoder button, low = pressed

#ifdef ENCODER_REVERSED
#define MS_DEFAULT_ENC MS_ENC
#else
#define MS_DEFAULT_ENC 0
#endif
#ifdef ROTATE_PANEL
#define MS_DEFAULT_PANEL MS_PANEL
#else
#define MS_DEFAULT_PANEL 0
#endif

// The saved setup, or the build's defaults when none is saved.
static uint8_t msLoad() {
  uint8_t v = EEPROM.read(MS_ADDR);
  return (v & 0xFC) == MS_TAG ? v & (MS_ENC | MS_PANEL) : MS_DEFAULT_ENC | MS_DEFAULT_PANEL;
}

// Output number on the board for output o (0-5) of the panel.
static inline uint8_t msOut(uint8_t o, uint8_t ms) {
  return (ms & MS_PANEL) ? (o < 3 ? o + 3 : o - 3) : o;
}

// libModulove's rotated table has OUT4 on D1; the turned panel's OUT4 is the board's OUT1 (D5).
template <class HW>
static void msFixLibOut4(HW &hw, uint8_t ms) {
  if (ms & MS_PANEL) hw.outputs[3].Init(5, 14);
}

// Texts of the setup screen: bar per page, values, hints.
static const char MS_S0[] PROGMEM = "SETUP 1/3  ENCODER";
static const char MS_S1[] PROGMEM = "SETUP 2/3  PANEL";
static const char MS_S2[] PROGMEM = "SETUP 3/3  SAVE";
static const char MS_S3[] PROGMEM = "TURN\nCLOCKWISE";
static const char MS_S4[] PROGMEM = "NORMAL";
static const char MS_S5[] PROGMEM = "REVERSED";
static const char MS_S6[] PROGMEM = "UPSIDE\nDOWN";
static const char MS_S7[] PROGMEM = "SAVE AND\nSTART";
static const char MS_S8[] PROGMEM = "click: next";
static const char MS_S9[] PROGMEM = "turn:flip click:next";
static const char MS_SA[] PROGMEM = "click: save + start";
static const char *const MS_STR[] PROGMEM = { MS_S0, MS_S1, MS_S2, MS_S3, MS_S4, MS_S5, MS_S6, MS_S7, MS_S8, MS_S9, MS_SA };

template <class D>
static void __attribute__((noinline)) msText(D &d, uint8_t x, uint8_t y, uint8_t size, uint8_t i) {
  d.setCursor(x, y);
  d.setTextSize(size);
  d.print((const __FlashStringHelper *)pgm_read_word(&MS_STR[i]));
}

template <class D>
static void msDraw(D &d, uint8_t page, uint8_t f, bool turned) {
  d.setRotation(f & MS_PANEL ? 2 : 0);
  d.clearDisplay();
  d.fillRect(0, 0, 128, 11, 1);
  d.setTextColor(0);
  msText(d, 2, 2, 1, page);
  d.setTextColor(1);
  uint8_t v = page == 0 ? (!turned ? 3 : (f & MS_ENC) ? 5 : 4) : page == 1 ? ((f & MS_PANEL) ? 6 : 4) : 7;
  msText(d, 0, 17, 2, v);
  msText(d, 0, 56, 1, 8 + page);
  d.display();  // i2cGuardBegin() made every display transfer give up after 25 ms
}

// The pins are read from the ports (the same on ATmega328P and LGT8F328P): A = D2 = PD2,
// B = D3 = PD3, button = D12 = PB4.
#define MS_AB() ((PIND >> 2) & 3)        // bit 0 = A, bit 1 = B; 1 = high, 3 = at rest
#define MS_SW_DOWN() (!(PINB & _BV(4)))

// The setup screen. Returns the new setup (saved when it was left with SAVE).
template <class D>
static __attribute__((noinline)) uint8_t msScreen(D &d, uint8_t f) {
  i2cGuardBegin();
  d.begin(0x02 /* SSD1306_SWITCHCAPVCC */, 0x3C);
  DDRD &= ~(_BV(2) | _BV(3));  // encoder pins: inputs with pull-ups
  PORTD |= _BV(2) | _BV(3);
  uint8_t page = 0, ab = 3, lead = 3, low = 0;
  bool turned = false, down = true, armed = false, redraw = true;
  uint8_t tb = millis();
  for (;;) {
    if (redraw) {
      msDraw(d, page, f, turned);
      redraw = false;
    }
    uint8_t s = MS_AB();
    if (s != ab) {
      if (s == 0 && !low) {  // both low: one pin led, so the direction is known
        low = 1;
        lead = ab;           // 2 = A went low first, 1 = B went low first
      }
      if (s == 3 && low) {   // back at rest after both were low: one detent
        low = 0;
        if (page == 0) {
          f = (f & ~MS_ENC) | (lead == 1 ? MS_ENC : 0);
          turned = true;
        } else if (page == 1) {
          f ^= MS_PANEL;
        }
        redraw = page < 2;
      }
      ab = s;
    }
    bool p = MS_SW_DOWN();
    if (p != down && (uint8_t)((uint8_t)millis() - tb) >= 30) {
      tb = millis();
      down = p;
      if (!p) {                // released; the release of the power-on hold only arms the button
        if (!armed) {
          armed = true;
        } else if (page < 2) {
          page++;
          redraw = true;
        } else {
          EEPROM.update(MS_ADDR, MS_TAG | f);
          d.clearDisplay();
          d.display();
          return f;
        }
      }
    }
  }
}

// Call first in setup(), before the display is started. Returns the setup (MS_ENC, MS_PANEL).
// With the button held at power-on (0.5 s), the setup screen opens first.
template <class D>
static uint8_t moduleSetup(D &d) {
  uint8_t f = msLoad();
  DDRB &= ~_BV(4);  // button: input with pull-up
  PORTB |= _BV(4);
  delayMicroseconds(50);
  uint16_t t0 = millis();
  while (MS_SW_DOWN())
    if ((uint16_t)((uint16_t)millis() - t0) >= 500) return msScreen(d, f);
  return f;
}
