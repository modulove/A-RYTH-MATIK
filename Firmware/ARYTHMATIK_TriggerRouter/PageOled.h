#pragma once

#include <Adafruit_GFX.h>

class PageOled : public Adafruit_GFX {
 public:
  static constexpr uint8_t PageCount = 8;
  static constexpr uint16_t White = 1;
  enum class BootScreen : uint8_t { Active, Complete, Failed };

  PageOled() : Adafruit_GFX(128, 64) {}

  bool begin();
  BootScreen updateBootScreen(const __FlashStringHelper* firmwareName);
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
  uint8_t bootPage = 0;
  uint32_t bootShownAt = 0;

  bool sendPageData();
};
