#pragma once
#include <Arduino.h>
#include <SPI.h>
#include <functional>
#include <Adafruit_GFX.h>
#include "board_pins.h"
#include "hue_config.h"

enum class EpdController : uint8_t {
  SSD1677 = 0,
  SSD2677 = 1,
  UC8179  = 2
};

class EpdDriver {
public:
  void begin(bool wokeFromDeepSleep);
  void powerDownForSleep();

  // Renders the 480x800 dark-mode portrait UI into the 1-bit GFXcanvas1 and
  // streams it to the detected 3.97" 800x480 controller (SSD1677 / SSD2677 / UC8179).
  void renderFrame(const std::function<void(Adafruit_GFX&)>& drawFn, bool forceFullRefresh = false);

  // Live hardware diagnostics (callable via Serial Monitor)
  void setController(EpdController ctrl);
  EpdController controller() const { return m_controller; }
  void setPortraitFlip(bool flip180);
  void setMirrorX(bool mirrorX);
  void fillSolidTest(bool white);
  void printDiagnostics();

  uint8_t partialCount() const;
  void resetPartialCount();

private:
  GFXcanvas1* m_canvas = nullptr;
  EpdController m_controller = EpdController::SSD1677;
  bool m_needsBaseFrame = true;
  bool m_flip180 = false;
  bool m_mirrorX = false;

  void ensurePowerRail(bool on);
  void hardwareReset();
  uint8_t probeChipReg(uint8_t reg);

  void writeCmd(uint8_t cmd);
  void writeData(uint8_t data);
  void writeDataBuf(const uint8_t* buf, size_t len);
  void waitBusy(const char* tag, bool busyActiveHigh, uint32_t timeoutMs = 4500);

  // Solomon Systech SSD1677 / SSD2677 800x480 routines
  void initSolomon(bool isSsd2677);
  void flushSolomon(bool fullRefresh);

  // UltraChip UC8179 fallback 800x480 routines
  void initUc8179();
  void flushUc8179();

  // Pack one landscape hardware row (py: 0..479 -> 100 bytes = 800 pixels) from 480x800 canvas
  void packLandscapeRow(int py, uint8_t* row100) const;
};
