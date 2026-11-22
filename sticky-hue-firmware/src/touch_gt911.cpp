#include "touch_gt911.h"

static constexpr uint16_t REG_COMMAND     = 0x8040; // 0x00 = Read Coordinates, 0x02 = Soft Reset, 0x05 = Sleep
static constexpr uint16_t REG_CONFIG_VER  = 0x8047; // Config block start (186 bytes: 0x8047..0x8100)
static constexpr uint16_t REG_CONFIG_RES  = 0x8048; // 4 bytes: X_MAX (LE), Y_MAX (LE)
static constexpr uint16_t REG_TOUCH_NUM   = 0x804C; // Max touch points (typically 5 or 10)
static constexpr uint16_t REG_MOD_SW1     = 0x804D; // Bits 1..0 = INT trigger mode (0=rising, 1=falling, 2=low, 3=high)
static constexpr uint16_t REG_MOD_SW2     = 0x804E; // Module switch 2
static constexpr uint16_t REG_REFRESH_RT  = 0x8056; // Coordinate report rate (ms)
static constexpr uint16_t REG_CHKSUM      = 0x80FF; // Config checksum
static constexpr uint16_t REG_PRODUCT_ID  = 0x8140; // 12 bytes: ID[4], FW[2], Xmax[2], Ymax[2], Vendor[1], Res[1]
static constexpr uint16_t REG_STATUS      = 0x814E; // Bit 7 = buffer ready, Bits 3..0 = touch count
static constexpr uint16_t REG_POINT0      = 0x8150; // 4 bytes: X (LE), Y (LE)

bool TouchGt911::probeAddr(uint8_t addr) {
  Wire.beginTransmission(addr);
  return (Wire.endTransmission(true) == 0);
}

bool TouchGt911::readRegsEx(uint16_t reg, uint8_t* buf, size_t len, bool sendStop) {
  Wire.beginTransmission(m_addr);
  Wire.write(static_cast<uint8_t>(reg >> 8));
  Wire.write(static_cast<uint8_t>(reg & 0xFF));
  if (Wire.endTransmission(sendStop) != 0) {
    return false;
  }
  const int got = Wire.requestFrom(static_cast<int>(m_addr), static_cast<int>(len));
  if (got != static_cast<int>(len)) {
    return false;
  }
  for (size_t i = 0; i < len; ++i) {
    buf[i] = static_cast<uint8_t>(Wire.read());
  }
  return true;
}

bool TouchGt911::readRegs(uint16_t reg, uint8_t* buf, size_t len) {
  return readRegsEx(reg, buf, len, !m_useRepeatedStart);
}

bool TouchGt911::writeReg8(uint16_t reg, uint8_t val) {
  Wire.beginTransmission(m_addr);
  Wire.write(static_cast<uint8_t>(reg >> 8));
  Wire.write(static_cast<uint8_t>(reg & 0xFF));
  Wire.write(val);
  return (Wire.endTransmission(true) == 0);
}

bool TouchGt911::hardwareInit(uint8_t mode) {
  // Cold power-cycle GT911 via GPIO 42 so stale state from prior boots/deep-sleep is fully cleared
  pinMode(PIN_TOUCH_EN, OUTPUT);
  pinMode(PIN_TOUCH_RST, OUTPUT);
  pinMode(PIN_TOUCH_INT, OUTPUT);
  digitalWrite(PIN_TOUCH_EN, LOW);
  digitalWrite(PIN_TOUCH_RST, LOW);
  digitalWrite(PIN_TOUCH_INT, LOW);
  delay(35);

  if (mode == 2) {
    // Mode 2: Passive boot (let board pull-ups/pull-downs select strap naturally)
    pinMode(PIN_TOUCH_INT, INPUT);
    digitalWrite(PIN_TOUCH_RST, HIGH);
    digitalWrite(PIN_TOUCH_EN, HIGH);
    delay(140);
  } else {
    // Mode 0 = 0x5D (INT=LOW), Mode 1 = 0x14 (INT=HIGH) per Goodix GT911 Datasheet Fig 6-1
    const bool addr14 = (mode == 1);
    digitalWrite(PIN_TOUCH_EN, HIGH);
    delay(20); // Wait for 3.3V touch rail to stabilize while RST=LOW

    digitalWrite(PIN_TOUCH_INT, addr14 ? HIGH : LOW);
    delay(2);  // T1 >= 100us before RST rising edge

    digitalWrite(PIN_TOUCH_RST, HIGH);
    delay(10); // T2 >= 5ms address latch hold

    // T3 >= 50ms: hold INT LOW while GT911 boots its internal DSP and loads flash config
    digitalWrite(PIN_TOUCH_INT, LOW);
    delay(55);

    // Release INT to high-impedance input so GT911 can signal touch interrupts
    pinMode(PIN_TOUCH_INT, INPUT);
    delay(65); // T4: wait for full firmware initialization
  }

  Wire.begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL, 100000);
  delay(10);

  const uint8_t firstTry  = (mode == 1) ? GT911_ADDR_SECONDARY : GT911_ADDR_PRIMARY;
  const uint8_t secondTry = (mode == 1) ? GT911_ADDR_PRIMARY   : GT911_ADDR_SECONDARY;

  if (probeAddr(firstTry)) {
    m_addr = firstTry;
    m_online = true;
    return true;
  }
  if (probeAddr(secondTry)) {
    m_addr = secondTry;
    m_online = true;
    return true;
  }
  m_online = false;
  return false;
}

bool TouchGt911::inspectChip(uint8_t& cfgVerOut, uint8_t& touchNumOut, bool logDetails) {
  cfgVerOut = 0;
  touchNumOut = 0;
  if (!m_online) return false;

  // Read 12-byte read-only Product Info block (0x8140..0x814B)
  uint8_t info[12] = { 0 };
  const bool okInfo = readRegs(REG_PRODUCT_ID, info, sizeof(info));
  char prodId[5] = { 0 };
  if (okInfo) {
    memcpy(prodId, info, 4);
  }
  const uint16_t fwVer  = static_cast<uint16_t>(info[4]) | (static_cast<uint16_t>(info[5]) << 8);
  const uint16_t liveX  = static_cast<uint16_t>(info[6]) | (static_cast<uint16_t>(info[7]) << 8);
  const uint16_t liveY  = static_cast<uint16_t>(info[8]) | (static_cast<uint16_t>(info[9]) << 8);
  const uint8_t vendor  = info[10];

  // Read 16-byte Config Header (0x8047..0x8056) and Checksum/Fresh (0x80FF..0x8100)
  uint8_t cfg[16] = { 0 };
  bool okCfg = readRegs(REG_CONFIG_VER, cfg, sizeof(cfg));

  // If STOP-framed read returned all zeros on config block, test Repeated-START framing automatically
  if (okCfg && cfg[0] == 0x00 && cfg[5] == 0x00 && !m_useRepeatedStart) {
    uint8_t cfgRs[16] = { 0 };
    if (readRegsEx(REG_CONFIG_VER, cfgRs, sizeof(cfgRs), false) && (cfgRs[0] != 0x00 || cfgRs[5] != 0x00)) {
      m_useRepeatedStart = true;
      memcpy(cfg, cfgRs, sizeof(cfg));
      Serial.println("[Touch] Switched I2C framing to Repeated-START (config block readable!)");
    }
  }

  uint8_t tail[2] = { 0 };
  const bool okTail = readRegs(REG_CHKSUM, tail, sizeof(tail));

  cfgVerOut   = cfg[0]; // 0x8047
  const uint16_t cfgX = static_cast<uint16_t>(cfg[1]) | (static_cast<uint16_t>(cfg[2]) << 8);
  const uint16_t cfgY = static_cast<uint16_t>(cfg[3]) | (static_cast<uint16_t>(cfg[4]) << 8);
  touchNumOut = cfg[5]; // 0x804C
  const uint8_t sw1   = cfg[6]; // 0x804D
  const uint8_t sw2   = cfg[7]; // 0x804E
  const uint8_t rate  = cfg[15]; // 0x8056

  // Prefer live active resolution (0x8146..0x8149) if valid, else config resolution (0x8048..0x804B)
  if (liveX >= 200 && liveX <= 2048 && liveY >= 200 && liveY <= 2048) {
    m_cfgMaxX = liveX;
    m_cfgMaxY = liveY;
  } else if (cfgX >= 200 && cfgX <= 2048 && cfgY >= 200 && cfgY <= 2048) {
    m_cfgMaxX = cfgX;
    m_cfgMaxY = cfgY;
  }

  if (logDetails) {
    uint8_t status = 0;
    const bool okSt = readRegs(REG_STATUS, &status, 1);
    Serial.printf("[Touch] GT911 @ 0x%02X | ID='%s' fw=0x%04X vnd=0x%02X | live=%ux%u cfg=%ux%u (okInfo=%d okCfg=%d)\n",
                  m_addr, prodId, fwVer, vendor, liveX, liveY, cfgX, cfgY, okInfo ? 1 : 0, okCfg ? 1 : 0);
    Serial.printf("[Touch] CfgHdr: ver=0x%02X pts=%u sw1=0x%02X sw2=0x%02X rate=0x%02X chk=0x%02X(ok=%d) st=0x%02X(ok=%d) INT=%d\n",
                  cfgVerOut, touchNumOut, sw1, sw2, rate, tail[0], okTail ? 1 : 0, status, okSt ? 1 : 0,
                  digitalRead(PIN_TOUCH_INT));
  }
  return okInfo;
}

bool TouchGt911::begin(int8_t savedRotOverride) {
  m_useRepeatedStart = false;
  uint8_t cfgVer = 0, touchNum = 0;

  // Attempt 0: Standard 0x5D datasheet cold reset (55ms INT hold)
  if (hardwareInit(0)) {
    inspectChip(cfgVer, touchNum, false);
  }

  // If chip responded but config header read all zeros, automatically try 0x14 strap & passive boot!
  if (!m_online || (cfgVer == 0x00 && touchNum == 0x00)) {
    Serial.printf("[Touch] 0x5D boot yielded online=%d ver=0x%02X pts=%u — trying 0x14 strap...\n",
                  m_online ? 1 : 0, cfgVer, touchNum);
    if (hardwareInit(1)) {
      inspectChip(cfgVer, touchNum, false);
    }
  }

  if (!m_online || (cfgVer == 0x00 && touchNum == 0x00)) {
    Serial.printf("[Touch] 0x14 boot yielded online=%d ver=0x%02X pts=%u — trying passive boot...\n",
                  m_online ? 1 : 0, cfgVer, touchNum);
    if (hardwareInit(2)) {
      inspectChip(cfgVer, touchNum, false);
    }
  }

  if (!m_online) {
    Serial.println("[Touch] GT911 NOT DETECTED on 0x5D or 0x14");
    return false;
  }

  // Ensure normal coordinate reading mode (0x8040 = 0x00) and clear any latched status (0x814E = 0x00)
  writeReg8(REG_COMMAND, 0x00);
  delay(5);
  writeReg8(REG_STATUS, 0x00);
  delay(5);

  inspectChip(cfgVer, touchNum, /*logDetails=*/true);

  if (cfgVer == 0x00 && touchNum == 0x00) {
    Serial.println("[Touch] WARNING: GT911 config block (0x8047..0x8056) is all 0x00! Run 'touch dump' in Serial.");
  }

  // Auto-match orientation to active panel resolution unless overridden in NVS.
  // SeeedStudio reTerminal Sticky 3.97" GT911 (480x800 portrait) reports mirrored Y-axis -> rot=2 (flipY)!
  if (savedRotOverride >= 0 && savedRotOverride <= 7) {
    m_rot = static_cast<uint8_t>(savedRotOverride);
  } else {
    m_rot = (m_cfgMaxX > m_cfgMaxY) ? 4 : 2;
  }

  m_fingerDown = false;
  m_lastTouchSeenMs = 0;
  m_lastTapEmitMs = 0;
  m_lastIntLogMs = 0;
  m_i2cErrStreak = 0;
  m_lastIntLevel = digitalRead(PIN_TOUCH_INT);

  Serial.printf("[Touch] Ready | active=%ux%u | rot=%u | rs=%d\n",
                m_cfgMaxX, m_cfgMaxY, m_rot, m_useRepeatedStart ? 1 : 0);
  return true;
}

bool TouchGt911::reinitMode(uint8_t mode) {
  m_useRepeatedStart = false;
  if (!hardwareInit(mode)) {
    Serial.printf("[Touch] reinit mode %u FAILED (no I2C ACK)\n", mode);
    return false;
  }
  writeReg8(REG_COMMAND, 0x00);
  delay(5);
  writeReg8(REG_STATUS, 0x00);
  delay(5);
  uint8_t v = 0, p = 0;
  inspectChip(v, p, true);
  m_lastIntLevel = digitalRead(PIN_TOUCH_INT);
  return true;
}

void TouchGt911::setRotation(uint8_t rot) {
  m_rot = rot & 0x07;
  Serial.printf("[Touch] Orientation set -> rot=%u (swap=%d flipX=%d flipY=%d)\n",
                m_rot, (m_rot & 4) ? 1 : 0, (m_rot & 1) ? 1 : 0, (m_rot & 2) ? 1 : 0);
}

void TouchGt911::printDiagnostics() {
  uint8_t v = 0, p = 0;
  inspectChip(v, p, true);
  Serial.printf("[Touch] State: online=%d addr=0x%02X active=%ux%u rot=%u rs=%d INT=%d EN=%d\n",
                m_online ? 1 : 0, m_addr, m_cfgMaxX, m_cfgMaxY, m_rot,
                m_useRepeatedStart ? 1 : 0, digitalRead(PIN_TOUCH_INT), digitalRead(PIN_TOUCH_EN));
}

void TouchGt911::dumpConfigHex() {
  if (!m_online) {
    Serial.println("[Touch] Offline — cannot dump registers");
    return;
  }
  Serial.println("[Touch] --- Product Info 0x8140..0x814F ---");
  uint8_t info[16] = { 0 };
  if (readRegs(0x8140, info, 16)) {
    Serial.print("0x8140: ");
    for (int i = 0; i < 16; ++i) Serial.printf("%02X ", info[i]);
    Serial.println();
  } else {
    Serial.println("0x8140: READ FAILED");
  }

  Serial.println("[Touch] --- Config Block 0x8047..0x8100 (186 bytes) ---");
  for (uint16_t off = 0; off < 186; off += 16) {
    const size_t chunk = (186 - off >= 16) ? 16 : (186 - off);
    uint8_t row[16] = { 0 };
    const uint16_t reg = REG_CONFIG_VER + off;
    Serial.printf("0x%04X: ", reg);
    if (readRegs(reg, row, chunk)) {
      for (size_t i = 0; i < chunk; ++i) Serial.printf("%02X ", row[i]);
      Serial.println();
    } else {
      Serial.println("READ FAILED");
    }
  }
}

void TouchGt911::clearPending() {
  if (!m_online) return;
  writeReg8(REG_STATUS, 0x00);
  m_fingerDown = false;
}

void TouchGt911::powerDown() {
  if (m_online) {
    writeReg8(REG_STATUS, 0x00);
  }
  digitalWrite(PIN_TOUCH_RST, LOW);
  pinMode(PIN_TOUCH_INT, OUTPUT);
  digitalWrite(PIN_TOUCH_INT, LOW);
  digitalWrite(PIN_TOUCH_EN, LOW);
  m_online = false;
  m_fingerDown = false;
}

void TouchGt911::mapToUi(uint16_t rawX, uint16_t rawY, int16_t& uiX, int16_t& uiY) const {
  const int32_t srcW = (m_cfgMaxX > 0) ? m_cfgMaxX : EPD_WIDTH;
  const int32_t srcH = (m_cfgMaxY > 0) ? m_cfgMaxY : EPD_HEIGHT;
  const int32_t nx = constrain(static_cast<int32_t>(rawX), 0, srcW);
  const int32_t ny = constrain(static_cast<int32_t>(rawY), 0, srcH);

  int16_t x, y;
  if (m_rot & 4) {
    // Swap X/Y axes (e.g. 800x480 landscape touch glass -> 480x800 portrait UI)
    x = static_cast<int16_t>((ny * (EPD_WIDTH - 1)) / srcH);
    y = static_cast<int16_t>((nx * (EPD_HEIGHT - 1)) / srcW);
  } else {
    x = static_cast<int16_t>((nx * (EPD_WIDTH - 1)) / srcW);
    y = static_cast<int16_t>((ny * (EPD_HEIGHT - 1)) / srcH);
  }

  if (m_rot & 1) x = (EPD_WIDTH - 1) - x;
  if (m_rot & 2) y = (EPD_HEIGHT - 1) - y;

  uiX = constrain(x, 0, EPD_WIDTH - 1);
  uiY = constrain(y, 0, EPD_HEIGHT - 1);
}

bool TouchGt911::pollTap(int16_t& uiX, int16_t& uiY) {
  if (!m_online) return false;

  const uint32_t now = millis();
  if (m_fingerDown && (now - m_lastTouchSeenMs > 240)) {
    m_fingerDown = false;
  }

  const int intLevel = digitalRead(PIN_TOUCH_INT);
  const bool intChanged = (m_lastIntLevel >= 0 && intLevel != m_lastIntLevel);

  uint8_t status = 0;
  if (!readRegs(REG_STATUS, &status, 1)) {
    m_i2cErrStreak++;
    if (m_i2cErrStreak >= 5) {
      Serial.println("[Touch] I2C read error on 0x814E — reinitializing GT911...");
      m_i2cErrStreak = 0;
      begin(static_cast<int8_t>(m_rot));
    }
    return false;
  }
  m_i2cErrStreak = 0;

  if (m_watchMode && intChanged && (now - m_lastIntLogMs >= 150)) {
    Serial.printf("[Touch] INT edge: %d -> %d | status=0x%02X\n", m_lastIntLevel, intLevel, status);
    m_lastIntLogMs = now;
  }
  m_lastIntLevel = intLevel;

  if (m_watchMode && status != 0) {
    Serial.printf("[Touch] status=0x%02X INT=%d\n", status, intLevel);
  }

  // Bit 7 (0x80) indicates GT911 has fresh touch data ready in buffer
  if ((status & 0x80) == 0) {
    if ((status & 0x0F) > 0) {
      writeReg8(REG_STATUS, 0x00);
    }
    return false;
  }

  const uint8_t count = status & 0x0F;
  uint8_t pt[4] = { 0 };
  bool gotPoint = false;
  if (count > 0 && count <= 5) {
    gotPoint = readRegs(REG_POINT0, pt, 4);
  }

  // CRITICAL: Always write 0x00 back to 0x814E or GT911 will never report another touch!
  writeReg8(REG_STATUS, 0x00);

  if (count == 0) {
    m_fingerDown = false;
    return false;
  }

  if (!gotPoint) {
    return false;
  }

  m_lastTouchSeenMs = now;
  if (m_fingerDown) {
    // Finger still held from previous tap — ignore until lifted
    return false;
  }

  m_fingerDown = true;
  if (now - m_lastTapEmitMs < 200) {
    return false;
  }
  m_lastTapEmitMs = now;

  const uint16_t rawX = static_cast<uint16_t>(pt[0]) | (static_cast<uint16_t>(pt[1]) << 8);
  const uint16_t rawY = static_cast<uint16_t>(pt[2]) | (static_cast<uint16_t>(pt[3]) << 8);
  mapToUi(rawX, rawY, uiX, uiY);

  Serial.printf("[Touch] TAP raw=(%u,%u) active=(%u,%u) rot=%u -> ui=(%d,%d)\n",
                rawX, rawY, m_cfgMaxX, m_cfgMaxY, m_rot, uiX, uiY);
  return true;
}
