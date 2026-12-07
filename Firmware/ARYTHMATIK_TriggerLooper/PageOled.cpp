// SPDX-FileCopyrightText: 2026 s0ca
// SPDX-License-Identifier: MIT

#include "PageOled.h"

#include <Wire.h>
#include <avr/pgmspace.h>
#include <string.h>

namespace {
constexpr uint8_t address = 0x3C;
constexpr uint8_t command = 0x00;
constexpr uint8_t displayData = 0x40;
constexpr uint8_t dataPerTransfer = 31;  // Wire's 32-byte buffer also holds the control byte.
constexpr uint32_t standardBus = 100000UL;
constexpr uint32_t fastBusRate = 400000UL;
constexpr uint16_t bootHoldMs = 2000;
}

bool PageOled::begin() {
  // SSD1306 128x64, internal charge pump and horizontal addressing. Bytes 12 and 13 set the
  // orientation: 0xA1 0xC8 normal, 0xA0 0xC0 turned by 180 degrees.
  static const uint8_t init[] PROGMEM = {
    0xAE, 0xD5, 0x80, 0xA8, 63, 0xD3, 0, 0x40, 0x8D, 0x14,
    0x20, 0, 0xA1, 0xC8, 0xDA, 0x12, 0x81, 0xCF, 0xD9, 0xF1,
    0xDB, 0x40, 0xA4, 0xA6, 0x2E, 0xAF
  };
  Wire.setClock(standardBus);
  Wire.beginTransmission(address);
  Wire.write(command);
  for (uint8_t i = 0; i < sizeof init; ++i) {
    const uint8_t byte = pgm_read_byte(init + i);
    Wire.write(flipped && (i == 12 || i == 13) ? byte & 0xF0 : byte);  // 0xA1 -> 0xA0, 0xC8 -> 0xC0
  }
  if (Wire.endTransmission() != 0) {
    return false;
  }
  if (fastBus) {
    Wire.setClock(fastBusRate);
  }
  return true;
}

PageOled::BootScreen PageOled::updateBootScreen(const __FlashStringHelper* firmwareName,
                                                 const __FlashStringHelper* version,
                                                 const __FlashStringHelper* chip) {
  if (bootPage < PageCount) {
    // The whole screen is drawn for every page; drawing outside the page is clipped.
    startPage(bootPage);
    setCursor((Width - strlen_P(reinterpret_cast<PGM_P>(chip)) * 6) / 2, 4);
    print(chip);
    setCursor(28, 16);
    print(F("A-RYTH-MATIK"));
    setCursor((Width - strlen_P(reinterpret_cast<PGM_P>(firmwareName)) * 6) / 2, 24);
    print(firmwareName);
    for (uint8_t step = 0; step < 6; ++step) {
      const uint8_t x = 38 + 9 * step;
      if (0b101001 & (1 << step)) {
        fillRect(x, 40, 7, 7, White);
      } else {
        drawRect(x, 40, 7, 7, White);
      }
    }
    setCursor(0, 56);
    print(version);
    setCursor(102, 56);
    print(F("s0ca"));
    if (!sendPage()) {
      bootPage = PageCount + 1;
      return BootScreen::Failed;
    }
    if (++bootPage == PageCount) {
      bootShownAt = millis();
    }
    return BootScreen::Active;
  }
  if (bootPage == PageCount) {
    if (millis() - bootShownAt < bootHoldMs) {
      return BootScreen::Active;
    }
    ++bootPage;
  }
  return BootScreen::Complete;
}

void PageOled::startPage(uint8_t page) {
  pageTop = page * 8;
  memset(pixels, 0, sizeof pixels);
}

bool PageOled::sendPage() {
  if (sendPageData()) {
    return true;
  }
  if (!fastBus) {
    return false;
  }
  fastBus = false;
  Wire.setClock(standardBus);
  return sendPageData();
}

bool PageOled::sendPageData() {
  const uint8_t page = pageTop / 8;
  const uint8_t window[] = {command, 0x21, 0, Width - 1, 0x22, page, page};
  Wire.beginTransmission(address);
  Wire.write(window, sizeof window);
  if (Wire.endTransmission() != 0) {
    return false;
  }

  for (uint8_t column = 0; column < Width; column += dataPerTransfer) {
    const uint8_t remaining = Width - column;
    const uint8_t count = remaining < dataPerTransfer ? remaining : dataPerTransfer;
    Wire.beginTransmission(address);
    Wire.write(displayData);
    Wire.write(pixels + column, count);
    if (Wire.endTransmission() != 0) {
      return false;
    }
  }
  return true;
}

bool PageOled::covers(int16_t y, int16_t height) const {
  return y < pageTop + 8 && y + height > pageTop;
}

void PageOled::drawPixel(int16_t x, int16_t y, uint16_t color) {
  if (x < 0 || x >= Width || y < pageTop || y >= pageTop + 8) {
    return;
  }
  const uint8_t bit = uint8_t(1) << (y - pageTop);
  if (color) {
    pixels[x] |= bit;
  } else {
    pixels[x] &= ~bit;
  }
}

void PageOled::writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
  if (!covers(y, h)) {
    return;
  }
  const int16_t firstRow = y < pageTop ? pageTop : y;
  const int16_t lastRow = y + h < pageTop + 8 ? y + h : pageTop + 8;
  const int16_t firstColumn = x < 0 ? 0 : x;
  const int16_t lastColumn = x + w < Width ? x + w : Width;
  const uint8_t mask = (0xFFu << (firstRow - pageTop)) & (0xFFu >> (pageTop + 8 - lastRow));
  for (int16_t column = firstColumn; column < lastColumn; ++column) {
    if (color) {
      pixels[column] |= mask;
    } else {
      pixels[column] &= ~mask;
    }
  }
}

void PageOled::writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  writeFillRect(x, y, w, 1, color);
}

void PageOled::writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  writeFillRect(x, y, 1, h, color);
}

void SetupOled::display() {
  for (uint8_t page = 0; page < PageOled::PageCount; ++page) {
    oled.startPage(page);
    for (uint8_t i = 0; i < count; ++i) {
      const Op& op = ops[i];
      if (op.text) {
        oled.setCursor(op.x, op.y);
        oled.setTextSize(op.w);
        oled.setTextColor(op.color);
        oled.print(op.string);
      } else {
        oled.fillRect(op.x, op.y, op.w, op.h, op.color);
      }
    }
    oled.sendPage();
  }
}
