#include "epd_driver.h"

// Persist partial refresh counter & detected controller across deep sleep
RTC_DATA_ATTR static uint8_t s_rtcPartialRefreshCount = 0;

static constexpr int PANEL_W = 800; // Hardware source lines (100 bytes/row)
static constexpr int PANEL_H = 480; // Hardware gate lines
static constexpr int ROW_BYTES = PANEL_W / 8; // 100 bytes

void EpdDriver::ensurePowerRail(bool on) {
  pinMode(PIN_EPD_EN, OUTPUT);
  digitalWrite(PIN_EPD_EN, on ? HIGH : LOW);
  if (on) {
    delay(100); // Allow ePaper boost regulator & logic rails to fully stabilize
  }
}

void EpdDriver::hardwareReset() {
  digitalWrite(PIN_EPD_RST, HIGH);
  delay(20);
  digitalWrite(PIN_EPD_RST, LOW);
  delay(20);
  digitalWrite(PIN_EPD_RST, HIGH);
  delay(40);
}

// Bidirectional 3-wire SPI register read on GPIO 13 (SCK) / GPIO 14 (SDI/SDO).
// SeeedStudio reTerminal Sticky auto-detection reads reg 0x70: 0x07 => SSD2677, else SSD1677.
uint8_t EpdDriver::probeChipReg(uint8_t reg) {
  pinMode(PIN_EPD_CS, OUTPUT);
  pinMode(PIN_EPD_DC, OUTPUT);
  pinMode(PIN_EPD_SCK, OUTPUT);
  pinMode(PIN_EPD_MOSI, OUTPUT);

  digitalWrite(PIN_EPD_CS, HIGH);
  digitalWrite(PIN_EPD_SCK, LOW);
  delayMicroseconds(10);

  // Send command byte
  digitalWrite(PIN_EPD_DC, LOW);
  digitalWrite(PIN_EPD_CS, LOW);
  delayMicroseconds(5);
  for (int i = 7; i >= 0; --i) {
    digitalWrite(PIN_EPD_MOSI, (reg >> i) & 1);
    delayMicroseconds(2);
    digitalWrite(PIN_EPD_SCK, HIGH);
    delayMicroseconds(2);
    digitalWrite(PIN_EPD_SCK, LOW);
  }

  // Switch MOSI/SDI to input and read 2 response bytes
  digitalWrite(PIN_EPD_DC, HIGH);
  pinMode(PIN_EPD_MOSI, INPUT_PULLUP);
  delayMicroseconds(5);

  uint8_t b0 = 0, b1 = 0;
  for (int i = 7; i >= 0; --i) {
    digitalWrite(PIN_EPD_SCK, HIGH);
    delayMicroseconds(2);
    if (digitalRead(PIN_EPD_MOSI)) b0 |= (1u << i);
    digitalWrite(PIN_EPD_SCK, LOW);
    delayMicroseconds(2);
  }
  for (int i = 7; i >= 0; --i) {
    digitalWrite(PIN_EPD_SCK, HIGH);
    delayMicroseconds(2);
    if (digitalRead(PIN_EPD_MOSI)) b1 |= (1u << i);
    digitalWrite(PIN_EPD_SCK, LOW);
    delayMicroseconds(2);
  }

  digitalWrite(PIN_EPD_CS, HIGH);
  pinMode(PIN_EPD_MOSI, OUTPUT);

  Serial.printf("[EPD] Probe 0x%02X -> b0=0x%02X b1=0x%02X | BUSY=%d\n",
                reg, b0, b1, digitalRead(PIN_EPD_BUSY));
  return (b0 == 0x07 || b1 == 0x07) ? 0x07 : b0;
}

void EpdDriver::printDiagnostics() {
  SPI.end();
  hardwareReset();
  probeChipReg(0x70);
  probeChipReg(0x2F);
  // CRITICAL: Pass PIN_SD_MISO (12) — NEVER -1! On esp32-s3-devkitc-1, default MISO is GPIO 13,
  // which would silently overwrite PIN_EPD_SCK (GPIO 13) into an INPUT and kill the SPI clock!
  SPI.begin(PIN_EPD_SCK, PIN_SD_MISO, PIN_EPD_MOSI, PIN_EPD_CS);
  pinMode(PIN_EPD_CS, OUTPUT);
  digitalWrite(PIN_EPD_CS, HIGH);
  Serial.printf("[EPD] Active=%d | EN=%d RST=%d BUSY=%d\n",
                static_cast<int>(m_controller),
                digitalRead(PIN_EPD_EN),
                digitalRead(PIN_EPD_RST),
                digitalRead(PIN_EPD_BUSY));
}

void EpdDriver::writeCmd(uint8_t cmd) {
  SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_EPD_DC, LOW);
  digitalWrite(PIN_EPD_CS, LOW);
  SPI.transfer(cmd);
  digitalWrite(PIN_EPD_CS, HIGH);
  SPI.endTransaction();
}

void EpdDriver::writeData(uint8_t data) {
  SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_EPD_DC, HIGH);
  digitalWrite(PIN_EPD_CS, LOW);
  SPI.transfer(data);
  digitalWrite(PIN_EPD_CS, HIGH);
  SPI.endTransaction();
}

void EpdDriver::writeDataBuf(const uint8_t* buf, size_t len) {
  SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_EPD_DC, HIGH);
  digitalWrite(PIN_EPD_CS, LOW);
  SPI.writeBytes(buf, len);
  digitalWrite(PIN_EPD_CS, HIGH);
  SPI.endTransaction();
}

void EpdDriver::waitBusy(const char* tag, bool busyActiveHigh, uint32_t timeoutMs) {
  const uint32_t start = millis();
  const int busyLevel = busyActiveHigh ? HIGH : LOW;
  while (digitalRead(PIN_EPD_BUSY) == busyLevel) {
    if (millis() - start >= timeoutMs) {
      Serial.printf("[EPD] %s BUSY timeout (%lu ms, pin=%d)\n",
                    tag, (unsigned long)(millis() - start), digitalRead(PIN_EPD_BUSY));
      return;
    }
    delay(5);
  }
  Serial.printf("[EPD] %s done in %lu ms (BUSY=%d)\n",
                tag, (unsigned long)(millis() - start), digitalRead(PIN_EPD_BUSY));
}

void EpdDriver::begin(bool wokeFromDeepSleep) {
  // Deselect & power down shared MicroSD slot on SPI2 so it never interferes
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_SD_EN, OUTPUT);
  digitalWrite(PIN_SD_EN, LOW);

  pinMode(PIN_EPD_CS, OUTPUT);
  digitalWrite(PIN_EPD_CS, HIGH);
  pinMode(PIN_EPD_DC, OUTPUT);
  digitalWrite(PIN_EPD_DC, HIGH);
  pinMode(PIN_EPD_RST, OUTPUT);
  digitalWrite(PIN_EPD_RST, HIGH);
  pinMode(PIN_EPD_BUSY, INPUT);

  ensurePowerRail(true);
  hardwareReset();

  // Probe hardware controller ID BEFORE attaching hardware SPI peripheral
  uint8_t chipId = probeChipReg(0x70);
  probeChipReg(0x2F);
  m_controller = (chipId == 0x07) ? EpdController::SSD2677 : EpdController::SSD1677;
  Serial.printf("[EPD] Selected controller: %s\n",
                m_controller == EpdController::SSD2677 ? "SSD2677" : "SSD1677");

  // CRITICAL on esp32-s3-devkitc-1: default board MISO is GPIO 13 (our EPD_SCK!) and default SS is GPIO 10 (our SD_EN!).
  // Passing -1 for MISO/SS causes Arduino-ESP32 SPI.begin() to attach MISO to GPIO 13 and kill EPD_SCK!
  // Always pass explicit non-conflicting SPI2 pins: SCK=13, MISO=12 (PIN_SD_MISO), MOSI=14, SS=15.
  SPI.begin(PIN_EPD_SCK, PIN_SD_MISO, PIN_EPD_MOSI, PIN_EPD_CS);
  pinMode(PIN_EPD_CS, OUTPUT);
  digitalWrite(PIN_EPD_CS, HIGH);
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_SD_EN, OUTPUT);
  digitalWrite(PIN_SD_EN, LOW);
  Serial.printf("[EPD] SPI2 attached: SCK=%d MISO=%d MOSI=%d CS=%d\n",
                PIN_EPD_SCK, PIN_SD_MISO, PIN_EPD_MOSI, PIN_EPD_CS);

  if (!m_canvas) {
    m_canvas = new GFXcanvas1(EPD_WIDTH, EPD_HEIGHT);
  }
  m_canvas->setTextWrap(false);
  m_needsBaseFrame = true;
  (void)wokeFromDeepSleep;

  if (m_controller == EpdController::UC8179) {
    initUc8179();
  } else {
    initSolomon(m_controller == EpdController::SSD2677);
  }
}

void EpdDriver::setController(EpdController ctrl) {
  m_controller = ctrl;
  m_needsBaseFrame = true;
  const char* name = (ctrl == EpdController::SSD2677) ? "SSD2677"
                   : (ctrl == EpdController::UC8179)  ? "UC8179"
                                                      : "SSD1677";
  Serial.printf("[EPD] Switched controller -> %s\n", name);
  if (ctrl == EpdController::UC8179) {
    initUc8179();
  } else {
    initSolomon(ctrl == EpdController::SSD2677);
  }
}

void EpdDriver::setPortraitFlip(bool flip180) {
  m_flip180 = flip180;
  m_needsBaseFrame = true;
}

void EpdDriver::setMirrorX(bool mirrorX) {
  m_mirrorX = mirrorX;
  m_needsBaseFrame = true;
}

void EpdDriver::initSolomon(bool isSsd2677) {
  hardwareReset();
  waitBusy("Solomon reset", true, 1200);

  writeCmd(0x12); // SW Reset
  delay(15);
  waitBusy("Solomon swrst", true, 1500);

  // Internal Temperature Sensor
  writeCmd(0x18);
  writeData(0x80);

  // Booster Soft-Start Control (3.97" 800x480)
  writeCmd(0x0C);
  const uint8_t softStart[5] = { 0xAE, 0xC7, 0xC3, 0xC0, isSsd2677 ? (uint8_t)0x40 : (uint8_t)0x80 };
  writeDataBuf(softStart, sizeof(softStart));

  // Driver Output Control: 480 gate lines (0x01DF), SM=1 (0x02) for split-interlaced 3.97" panel!
  // Without SM=1 (0x02), the 680-gate SSD1677 splits into two 2x-compressed halves with a grey gap in the middle.
  writeCmd(0x01);
  const uint8_t mux[3] = { 0xDF, 0x01, 0x02 };
  writeDataBuf(mux, sizeof(mux));

  // Data Entry Mode: X increment, Y increment (0x03)
  writeCmd(0x11);
  writeData(0x03);

  // RAM X Address Window: 0..799 (16-bit LE: 0x0000 .. 0x031F)
  writeCmd(0x44);
  const uint8_t ramX[4] = { 0x00, 0x00, 0x1F, 0x03 };
  writeDataBuf(ramX, sizeof(ramX));

  // RAM Y Address Window: 0..479 (16-bit LE: 0x0000 .. 0x01DF)
  writeCmd(0x45);
  const uint8_t ramY[4] = { 0x00, 0x00, 0xDF, 0x01 };
  writeDataBuf(ramY, sizeof(ramY));

  // Border Waveform Control
  writeCmd(0x3C);
  writeData(0x01);

  // Display Update Control 1: bypass RED RAM as 0 for clean B/W full refresh
  writeCmd(0x21);
  const uint8_t ctrl1[2] = { 0x40, 0x00 };
  writeDataBuf(ctrl1, sizeof(ctrl1));

  // Reset RAM X/Y address counters
  writeCmd(0x4E);
  const uint8_t zero2[2] = { 0x00, 0x00 };
  writeDataBuf(zero2, 2);
  writeCmd(0x4F);
  writeDataBuf(zero2, 2);

  waitBusy("Solomon init", true, 1200);
}

void EpdDriver::initUc8179() {
  hardwareReset();
  delay(20);

  writeCmd(0x04); // Power ON
  waitBusy("UC8179 PON", false, 1500);

  writeCmd(0x00); // Panel Setting (PSR)
  writeData(0x1F);

  writeCmd(0x61); // Resolution Setting (TRES): 800x480
  const uint8_t tres[4] = { 0x03, 0x20, 0x01, 0xE0 };
  writeDataBuf(tres, sizeof(tres));

  writeCmd(0x50); // VCOM and Data Interval (CDI)
  writeData(0x97);
}

void EpdDriver::packLandscapeRow(int py, uint8_t* row100) const {
  const uint8_t* buf = m_canvas->getBuffer();
  // Portrait canvas is 480x800 (60 bytes per canvas row, MSB first)
  constexpr int canvasStride = EPD_WIDTH / 8; // 60

  for (int bx = 0; bx < ROW_BYTES; ++bx) {
    uint8_t outByte = 0;
    const int basePx = bx * 8;
    for (int bit = 0; bit < 8; ++bit) {
      const int px = basePx + bit; // 0..799 (vertical axis on upright reTerminal Sticky)
      int cx, cy;
      if (!m_flip180) {
        // Upright portrait: py (0..479) runs left-to-right, px (0..799) runs top-to-bottom
        cx = py;
        cy = px;
      } else {
        cx = (PANEL_H - 1) - py;
        cy = (PANEL_W - 1) - px;
      }
      if (m_mirrorX) {
        cx = (PANEL_H - 1) - cx;
      }
      const bool isWhite = (buf[cy * canvasStride + (cx >> 3)] & (0x80u >> (cx & 7))) != 0;
      if (isWhite) {
        outByte |= (0x80u >> bit);
      }
    }
    row100[bx] = outByte;
  }
}

void EpdDriver::flushSolomon(bool fullRefresh) {
  uint8_t row[ROW_BYTES];
  const uint8_t zero2[2] = { 0x00, 0x00 };

  // Reset RAM pointers to (0, 0)
  writeCmd(0x4E);
  writeDataBuf(zero2, 2);
  writeCmd(0x4F);
  writeDataBuf(zero2, 2);

  // Stream NEW frame to 0x24 BW RAM (48,000 bytes) in a single clean CS burst
  writeCmd(0x24);
  SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_EPD_DC, HIGH);
  digitalWrite(PIN_EPD_CS, LOW);
  for (int py = 0; py < PANEL_H; ++py) {
    packLandscapeRow(py, row);
    SPI.writeBytes(row, ROW_BYTES);
  }
  digitalWrite(PIN_EPD_CS, HIGH);
  SPI.endTransaction();

  if (fullRefresh) {
    // Also populate OLD frame 0x26 RAM so subsequent differential partial updates have clean base
    writeCmd(0x4E);
    writeDataBuf(zero2, 2);
    writeCmd(0x4F);
    writeDataBuf(zero2, 2);
    writeCmd(0x26);
    SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
    digitalWrite(PIN_EPD_DC, HIGH);
    digitalWrite(PIN_EPD_CS, LOW);
    for (int py = 0; py < PANEL_H; ++py) {
      packLandscapeRow(py, row);
      SPI.writeBytes(row, ROW_BYTES);
    }
    digitalWrite(PIN_EPD_CS, HIGH);
    SPI.endTransaction();

    writeCmd(0x21);
    const uint8_t ctrl1Full[2] = { 0x40, 0x00 };
    writeDataBuf(ctrl1Full, sizeof(ctrl1Full));
    writeCmd(0x3C);
    writeData(0x01); // Standard border waveform
    writeCmd(0x22);
    writeData(0xF7); // OTP Full Display Update (load temp + LUT + display + power down)
    writeCmd(0x20);  // Master Activation
    waitBusy("Solomon full", true, 5000);
  } else {
    writeCmd(0x21);
    const uint8_t ctrl1Part[2] = { 0x00, 0x00 };
    writeDataBuf(ctrl1Part, sizeof(ctrl1Part));
    writeCmd(0x3C);
    writeData(0x80); // Floating border during partial refresh
    writeCmd(0x22);
    writeData(0xFF); // Fast Partial Update
    writeCmd(0x20);  // Master Activation
    waitBusy("Solomon partial", true, 2500);
  }
}

void EpdDriver::flushUc8179() {
  uint8_t row[ROW_BYTES];

  writeCmd(0x10);
  for (int py = 0; py < PANEL_H; ++py) {
    packLandscapeRow(py, row);
    writeDataBuf(row, ROW_BYTES);
  }
  writeCmd(0x13);
  for (int py = 0; py < PANEL_H; ++py) {
    packLandscapeRow(py, row);
    writeDataBuf(row, ROW_BYTES);
  }

  writeCmd(0x12); // Display Refresh (DRF)
  delay(20);
  waitBusy("UC8179 refresh", false, 6000);
}

void EpdDriver::fillSolidTest(bool white) {
  if (!m_canvas) return;
  m_canvas->fillScreen(white ? COLOR_INK_FG : COLOR_INK_BG);
  if (m_controller == EpdController::UC8179) {
    flushUc8179();
  } else {
    flushSolomon(true);
  }
  m_needsBaseFrame = false;
  s_rtcPartialRefreshCount = 0;
}

uint8_t EpdDriver::partialCount() const {
  return s_rtcPartialRefreshCount;
}

void EpdDriver::resetPartialCount() {
  s_rtcPartialRefreshCount = 0;
}

void EpdDriver::renderFrame(const std::function<void(Adafruit_GFX&)>& drawFn, bool forceFullRefresh) {
  if (!m_canvas) return;
  drawFn(*m_canvas);

  const bool needsFull =
      m_needsBaseFrame || forceFullRefresh || (s_rtcPartialRefreshCount >= FULL_REFRESH_THRESHOLD);

  if (m_controller == EpdController::UC8179) {
    flushUc8179();
  } else {
    flushSolomon(needsFull);
  }

  if (needsFull) {
    m_needsBaseFrame = false;
    s_rtcPartialRefreshCount = 0;
  } else {
    s_rtcPartialRefreshCount++;
  }
}

void EpdDriver::powerDownForSleep() {
  if (m_controller == EpdController::UC8179) {
    writeCmd(0x02); // Power OFF
    waitBusy("UC8179 POF", false, 1000);
    writeCmd(0x07); // Deep Sleep
    writeData(0xA5);
  } else {
    writeCmd(0x10); // Solomon Deep Sleep Mode 1
    writeData(0x01);
  }
  delay(10);
  SPI.end();
  ensurePowerRail(false);
}
