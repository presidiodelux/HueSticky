#pragma once
#include <Arduino.h>
#include <vector>
#include "epd_driver.h"
#include "hue_client.h"

enum class AppScreen : uint8_t {
  ROOMS_GRID = 0,
  ROOM_CONTROL = 1,
  BRIDGE_SETUP = 2
};

struct TouchRect {
  int16_t x, y, w, h;
  bool contains(int16_t px, int16_t py) const {
    return px >= x && px <= (x + w) && py >= y && py <= (y + h);
  }
};

class UiRenderer {
public:
  // Sleek dark-mode ePaper views (480x800 portrait) rendered into GFXcanvas1
  void drawRoomsScreen(Adafruit_GFX& g,
                       const std::vector<HueRoomState>& rooms,
                       const String& wakeRoomId,
                       uint8_t batteryPct,
                       bool sleeping,
                       int page = 0,
                       uint32_t sleepTimeoutSec = DISPLAY_SLEEP_TIMEOUT_SEC);

  void drawRoomControlScreen(Adafruit_GFX& g,
                             const HueRoomState& room,
                             uint8_t batteryPct,
                             bool isWakeRoom,
                             bool sleeping,
                             uint32_t sleepTimeoutSec = DISPLAY_SLEEP_TIMEOUT_SEC);

  void drawSetupScreen(Adafruit_GFX& g,
                       const String& bridgeIp,
                       const String& apiKey,
                       uint8_t activeField,
                       const String& statusMsg,
                       bool sleeping = false,
                       uint32_t sleepTimeoutSec = DISPLAY_SLEEP_TIMEOUT_SEC);

  // Touch hit regions for Room Control screen (Hue Remote layout)
  static constexpr TouchRect RECT_BACK_BTN   = { 20,  18, 130,  56 };
  static constexpr TouchRect RECT_REFRESH    = { 386, 18,  74,  56 };
  static constexpr TouchRect RECT_POWER_BTN  = { 28, 168, 424, 162 };
  static constexpr TouchRect RECT_SCENE_BTN  = { 28, 354, 424, 162 };
  static constexpr TouchRect RECT_DIM_DOWN   = { 28, 558, 110, 156 };
  static constexpr TouchRect RECT_DIM_SLIDER = { 150, 558, 180, 156 };
  static constexpr TouchRect RECT_DIM_UP     = { 342, 558, 110, 156 };

  // Touch hit regions for Bridge Setup screen (Display Sleep Timeout controls)
  static constexpr TouchRect RECT_TIMEOUT_DOWN = { 28, 534, 96, 58 };
  static constexpr TouchRect RECT_TIMEOUT_UP   = { 356, 534, 96, 58 };

private:
  void drawStatusBar(Adafruit_GFX& g, const String& title, uint8_t batteryPct, bool sleeping, uint32_t sleepTimeoutSec);
};
