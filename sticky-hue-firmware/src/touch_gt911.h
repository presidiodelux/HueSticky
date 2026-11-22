#pragma once
#include <Arduino.h>
#include <Wire.h>
#include "board_pins.h"

// Native Goodix GT911 I2C capacitive touch driver for SeeedStudio reTerminal Sticky.
// Handles GPIO 42 power rail, RST/INT address-strap sequencing, automatic 0x5D / 0x14
// detection, 0x814E status clearing, edge-debounced tap detection, and orientation mapping.
class TouchGt911 {
public:
  bool begin(int8_t savedRotOverride = -1);
  void powerDown();

  // Polls GT911 status register 0x814E. Returns true ONCE per finger tap (rising edge)
  // and outputs mapped portrait UI coordinates (0..479, 0..799).
  bool pollTap(int16_t& uiX, int16_t& uiY);

  // Clears any latched touch status in 0x814E (call after slow ePaper refreshes)
  void clearPending();

  bool isOnline() const { return m_online; }
  uint8_t address() const { return m_addr; }
  uint8_t rotation() const { return m_rot; }
  void setRotation(uint8_t rot);
  void setWatchMode(bool enabled) { m_watchMode = enabled; }
  bool watchMode() const { return m_watchMode; }
  void printDiagnostics();
  void dumpConfigHex();
  bool reinitMode(uint8_t mode); // 0 = 0x5D strap, 1 = 0x14 strap, 2 = passive boot

private:
  bool m_online = false;
  uint8_t m_addr = GT911_ADDR_PRIMARY;
  bool m_useRepeatedStart = false;
  uint16_t m_cfgMaxX = EPD_WIDTH;
  uint16_t m_cfgMaxY = EPD_HEIGHT;
  uint8_t m_rot = 0; // Bit 2 = swap XY, Bit 1 = flip Y, Bit 0 = flip X
  bool m_watchMode = false;

  bool m_fingerDown = false;
  uint32_t m_lastTouchSeenMs = 0;
  uint32_t m_lastTapEmitMs = 0;
  uint32_t m_lastIntLogMs = 0;
  uint8_t m_i2cErrStreak = 0;
  int m_lastIntLevel = -1;

  bool hardwareInit(uint8_t mode);
  bool inspectChip(uint8_t& cfgVerOut, uint8_t& touchNumOut, bool logDetails);
  bool probeAddr(uint8_t addr);
  bool readRegs(uint16_t reg, uint8_t* buf, size_t len);
  bool readRegsEx(uint16_t reg, uint8_t* buf, size_t len, bool sendStop);
  bool writeReg8(uint16_t reg, uint8_t val);
  void mapToUi(uint16_t rawX, uint16_t rawY, int16_t& uiX, int16_t& uiY) const;
};
