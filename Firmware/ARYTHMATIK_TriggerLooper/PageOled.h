// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#pragma once

#include <Adafruit_GFX.h>
#include <Wire.h>

// SSD1306 128x64 drawn one 8-pixel page at a time: 128 bytes of RAM instead of a 1 KB frame.
class PageOled : public Adafruit_GFX {
 public:
  static constexpr uint8_t PageCount = 8;
  static constexpr uint16_t White = 1;
  enum class BootScreen : uint8_t { Active, Complete, Failed };

  PageOled() : Adafruit_GFX(128, 64) {}

  bool begin();
  // Turned by 180 degrees in the display itself (segment and COM order), for an upside-down
  // panel: drawing code and page order stay the same. Takes effect with the next begin().
  void setFlip(bool flip) {
    flipped = flip;
  }
  BootScreen updateBootScreen(const __FlashStringHelper* firmwareName,
                              const __FlashStringHelper* version, const __FlashStringHelper* chip);
  void startPage(uint8_t page);
  bool sendPage();
  bool covers(int16_t y, int16_t height) const;

  void drawPixel(int16_t x, int16_t y, uint16_t color) override;
  void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
  void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) override;
  void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) override;

 private:
  static constexpr uint8_t Width = 128;
  uint8_t pixels[Width] = {};
  uint8_t pageTop = 0;
  bool fastBus = true;
  bool flipped = false;
  uint8_t bootPage = 0;
  uint32_t bootShownAt = 0;

  bool sendPageData();
};

// The module setup screen (ModuleSetup.h) draws a whole frame and sends it with display().
// PageOled holds one page, so this adapter records the few drawing calls of that screen and
// plays them back for every page.
class SetupOled {
 public:
  explicit SetupOled(PageOled& oled) : oled(oled) {}
  bool begin(uint8_t, uint8_t) {
    Wire.begin();
    return oled.begin();
  }
  void setRotation(uint8_t rotation) {
    oled.setFlip(rotation == 2);
    oled.begin();
  }
  void clearDisplay() { count = 0; }
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    add(false, x, y, w, h, color, nullptr);
  }
  void setTextColor(uint16_t color) { textColor = color; }
  void setCursor(int16_t x, int16_t y) {
    cursorX = x;
    cursorY = y;
  }
  void setTextSize(uint8_t size) { textSize = size; }
  void print(const __FlashStringHelper* text) {
    add(true, cursorX, cursorY, textSize, 0, textColor, text);
  }
  void display();

 private:
  struct Op {
    bool text;
    int16_t x, y;
    uint8_t w, h;  // text: w = text size
    uint8_t color;
    const __FlashStringHelper* string;
  };
  static constexpr uint8_t MaxOps = 6;
  PageOled& oled;
  Op ops[MaxOps];
  uint8_t count = 0;
  uint8_t textColor = 1;
  uint8_t textSize = 1;
  int16_t cursorX = 0, cursorY = 0;

  void add(bool text, int16_t x, int16_t y, uint8_t w, uint8_t h, uint8_t color,
           const __FlashStringHelper* string) {
    if (count < MaxOps) {
      ops[count++] = {text, x, y, w, h, color, string};
    }
  }
};
