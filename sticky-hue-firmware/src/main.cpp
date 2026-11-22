#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>
#include <Preferences.h>
#include <esp_sleep.h>

#include "board_pins.h"
#include "hue_config.h"
#include "epd_driver.h"
#include "touch_gt911.h"
#include "hue_client.h"
#include "ui_renderer.h"

// ============================================================================
// RTC Memory Retained Across Deep Sleep (< 25 uA sleep current on ESP32-S3)
// ============================================================================
RTC_DATA_ATTR static char s_wakeRoomGroupId[12] = "";
RTC_DATA_ATTR static bool s_hasWakeRoom = false;

static EpdDriver g_epd;
static TouchGt911 g_touch;
static HueClient g_hue;
static UiRenderer g_ui;
static Preferences g_prefs;

static std::vector<HueRoomState> g_rooms;
static int g_activeRoomIdx = -1;
static int g_roomPage = 0;
static AppScreen g_screen = AppScreen::ROOMS_GRID;
static uint32_t g_lastActivityMs = 0;
static uint32_t g_sleepTimeoutMs = INACTIVITY_SLEEP_MS;
static bool g_buzzerInit = false;

// Top button (GPIO 4) 2-second long-press Wake / Sleep state
static uint32_t g_wakeBtnPressStartMs = 0;
static bool g_wakeBtnWaitRelease = false;

static String g_wifiSsid;
static String g_wifiPass;
static String g_bridgeIp;
static String g_apiKey;
static String g_setupStatus = "Tap Authenticate or configure via USB Serial";

static void initBuzzer() {
  if (g_buzzerInit) return;
  ledcSetup(0, 2200, 8);
  ledcAttachPin(PIN_BUZZER, 0);
  ledcWrite(0, 0);
  g_buzzerInit = true;
}

static void tactileClick() {
  if (!BUZZER_CLICK_ENABLED) return;
  initBuzzer();
  ledcWriteTone(0, 2200);
  delay(12);
  ledcWriteTone(0, 0);
}

static uint8_t readBatteryPercent() {
  // BQ27220 State-of-Charge register (0x2C) on I2C1
  Wire1.beginTransmission(BQ27220_ADDR);
  Wire1.write(0x2C);
  if (Wire1.endTransmission(false) == 0 && Wire1.requestFrom(BQ27220_ADDR, (uint8_t)2) == 2) {
    uint16_t soc = Wire1.read() | (Wire1.read() << 8);
    return static_cast<uint8_t>(constrain(soc, 0, 100));
  }
  return 92;
}

static void saveWakeRoom(const String& groupId) {
  if (!PERSIST_WAKE_ROOM) return;
  strncpy(s_wakeRoomGroupId, groupId.c_str(), sizeof(s_wakeRoomGroupId) - 1);
  s_wakeRoomGroupId[sizeof(s_wakeRoomGroupId) - 1] = '\0';
  s_hasWakeRoom = true;

  g_prefs.begin("stickyhue", false);
  g_prefs.putString("wake_room", groupId);
  g_prefs.end();
}

static int findRoomIndexByGroupId(const String& groupId) {
  for (size_t i = 0; i < g_rooms.size(); ++i) {
    if (g_rooms[i].groupId == groupId) return static_cast<int>(i);
  }
  return -1;
}

static void saveSleepTimeoutSec(uint32_t sec) {
  g_sleepTimeoutMs = sec * 1000UL;
  g_prefs.begin("stickyhue", false);
  g_prefs.putUInt("sleep_sec", sec);
  g_prefs.putUInt("sleep_cfg_def", static_cast<uint32_t>(DISPLAY_SLEEP_TIMEOUT_SEC));
  g_prefs.end();
}

static void renderCurrentScreen(bool sleeping = false, bool forceFull = false) {
  const uint8_t bat = readBatteryPercent();
  const uint32_t timeoutSec = g_sleepTimeoutMs / 1000UL;
  g_epd.renderFrame([&](Adafruit_GFX& g) {
    if (g_screen == AppScreen::ROOM_CONTROL && g_activeRoomIdx >= 0 && g_activeRoomIdx < (int)g_rooms.size()) {
      const auto& room = g_rooms[g_activeRoomIdx];
      const bool isWake = (room.groupId == String(s_wakeRoomGroupId));
      g_ui.drawRoomControlScreen(g, room, bat, isWake, sleeping, timeoutSec);
    } else if (g_screen == AppScreen::BRIDGE_SETUP) {
      g_ui.drawSetupScreen(g, g_bridgeIp, g_apiKey, 0, g_setupStatus, sleeping, timeoutSec);
    } else {
      g_ui.drawRoomsScreen(g, g_rooms, String(s_wakeRoomGroupId), bat, sleeping, g_roomPage, timeoutSec);
    }
  }, forceFull);

  // Drain any stale touch events latched during the ePaper refresh window
  if (!sleeping) {
    g_touch.clearPending();
    g_lastActivityMs = millis();
  }
}

static void enterDeepSleep() {
  Serial.println("[StickyHue] Entering deep sleep (Sleeping...zzz)...");

  // Keep the saved Wake Room visible on the e-ink screen while asleep (if configured)
  if (PERSIST_WAKE_ROOM && s_hasWakeRoom && g_screen != AppScreen::BRIDGE_SETUP) {
    int idx = findRoomIndexByGroupId(String(s_wakeRoomGroupId));
    if (idx >= 0) {
      g_activeRoomIdx = idx;
      g_screen = AppScreen::ROOM_CONTROL;
    }
  }

  renderCurrentScreen(/*sleeping=*/true, /*forceFull=*/false);
  g_epd.powerDownForSleep();

  // Power down touch rail & radio for ~22 uA deep sleep
  g_touch.powerDown();
  digitalWrite(PIN_BUZZER, LOW);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);

  // If the user triggered sleep by holding the top button (GPIO 4) for 2s,
  // wait for them to release it before arming EXT0 LOW wakeup!
  if (digitalRead(PIN_KEY_WAKE) == LOW) {
    Serial.println("[StickyHue] Waiting for top button release before sleep...");
    const uint32_t waitStart = millis();
    while (digitalRead(PIN_KEY_WAKE) == LOW && (millis() - waitStart < 10000)) {
      delay(20);
    }
    delay(60); // Debounce release
  }

  // Top button (GPIO 4) is ALWAYS the Wake / Sleep button (2s long press to wake)
  esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(PIN_KEY_WAKE), 0);
  Serial.flush();
  esp_deep_sleep_start();
}

static bool connectWifiFast() {
  if (g_wifiSsid.length() == 0 || g_wifiSsid == "YOUR_WIFI_SSID") {
    g_setupStatus = "Wi-Fi not set. Send via Serial: wifi <ssid> <pass>";
    Serial.println("[StickyHue] " + g_setupStatus);
    return false;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(g_wifiSsid.c_str(), g_wifiPass.c_str());
  Serial.printf("[StickyHue] Connecting to Wi-Fi '%s'...", g_wifiSsid.c_str());
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 6000) {
    delay(50);
  }
  const bool ok = (WiFi.status() == WL_CONNECTED);
  if (ok) {
    delay(150); // Allow lwIP/ARP stack to settle before first TLS handshake
    Serial.printf(" connected (%s)\n", WiFi.localIP().toString().c_str());
  } else {
    g_setupStatus = "Wi-Fi connect failed for " + g_wifiSsid;
    Serial.println(" FAILED");
  }
  return ok;
}

static void handleSerialConfig() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;

  g_lastActivityMs = millis();

  if (line.startsWith("wifi ")) {
    int sp = line.indexOf(' ', 5);
    if (sp > 5) {
      g_wifiSsid = line.substring(5, sp);
      g_wifiPass = line.substring(sp + 1);
      g_prefs.begin("stickyhue", false);
      g_prefs.putString("wifi_ssid", g_wifiSsid);
      g_prefs.putString("wifi_pass", g_wifiPass);
      g_prefs.end();
      Serial.println("[StickyHue] Saved Wi-Fi credentials. Connecting...");
      if (connectWifiFast() && g_hue.isConfigured() && g_hue.syncAllRoomsAndScenes(g_rooms)) {
        g_screen = AppScreen::ROOMS_GRID;
      }
      renderCurrentScreen(false, true);
    }
  } else if (line.startsWith("hue ")) {
    int sp = line.indexOf(' ', 4);
    if (sp > 4) {
      g_bridgeIp = line.substring(4, sp);
      g_apiKey = line.substring(sp + 1);
      g_prefs.begin("stickyhue", false);
      g_prefs.putString("bridge_ip", g_bridgeIp);
      g_prefs.putString("api_key", g_apiKey);
      g_prefs.end();
      g_hue.configure(g_bridgeIp, g_apiKey);
      Serial.println("[StickyHue] Saved Hue Bridge config. Syncing...");
      if (WiFi.status() == WL_CONNECTED && g_hue.syncAllRoomsAndScenes(g_rooms)) {
        g_screen = AppScreen::ROOMS_GRID;
      } else {
        g_setupStatus = g_hue.lastError().length() ? g_hue.lastError() : "Check Wi-Fi or Bridge key";
      }
      renderCurrentScreen(false, true);
    }
  } else if (line.startsWith("touch rot ")) {
    int r = line.substring(10).toInt();
    if (r >= 0 && r <= 7) {
      g_touch.setRotation(static_cast<uint8_t>(r));
      g_prefs.begin("stickyhue", false);
      g_prefs.putChar("touch_rot", static_cast<int8_t>(r));
      g_prefs.end();
    }
  } else if (line == "touch diag") {
    g_touch.printDiagnostics();
  } else if (line == "touch dump") {
    g_touch.dumpConfigHex();
  } else if (line == "touch reset 5d") {
    g_touch.reinitMode(0);
  } else if (line == "touch reset 14") {
    g_touch.reinitMode(1);
  } else if (line == "touch reset passive") {
    g_touch.reinitMode(2);
  } else if (line == "touch watch") {
    g_touch.setWatchMode(!g_touch.watchMode());
    Serial.printf("[Touch] Watch mode %s\n", g_touch.watchMode() ? "ON" : "OFF");
  } else if (line == "sleep") {
    enterDeepSleep();
  } else if (line.startsWith("timeout ")) {
    int sec = line.substring(8).toInt();
    const uint32_t clampedSec = (sec <= 0) ? 0UL : static_cast<uint32_t>(sec);
    saveSleepTimeoutSec(clampedSec);
    Serial.printf("[StickyHue] Display sleep timeout saved -> %lu s (0 = always awake)\n",
                  (unsigned long)clampedSec);
    renderCurrentScreen(false, false);
  } else if (line == "refresh") {
    renderCurrentScreen(false, true);
  } else if (line == "epd 1677") {
    g_epd.setController(EpdController::SSD1677);
    renderCurrentScreen(false, true);
  } else if (line == "epd 2677") {
    g_epd.setController(EpdController::SSD2677);
    renderCurrentScreen(false, true);
  } else if (line == "epd uc") {
    g_epd.setController(EpdController::UC8179);
    renderCurrentScreen(false, true);
  } else if (line == "epd white") {
    g_epd.fillSolidTest(true);
  } else if (line == "epd black") {
    g_epd.fillSolidTest(false);
  } else if (line == "epd flip") {
    static bool flipped = false;
    flipped = !flipped;
    g_epd.setPortraitFlip(flipped);
    renderCurrentScreen(false, true);
  } else if (line == "epd mirror") {
    static bool mirrored = false;
    mirrored = !mirrored;
    g_epd.setMirrorX(mirrored);
    renderCurrentScreen(false, true);
  } else if (line == "epd probe") {
    g_epd.printDiagnostics();
  }
}

void setup() {
  // Ground buzzer immediately so GPIO 48 never floats or chirps during boot
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);

  pinMode(PIN_KEY_WAKE, INPUT_PULLUP);
  pinMode(PIN_KEY_UP, INPUT_PULLUP);
  pinMode(PIN_KEY_DOWN, INPUT_PULLUP);

  Serial.begin(115200);
  delay(40);

  const esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();
  const bool wokeFromSleep = (wakeCause != ESP_SLEEP_WAKEUP_UNDEFINED);

  // Top button (GPIO 4) requires a continuous 2-second hold to wake from deep sleep!
  if (wakeCause == ESP_SLEEP_WAKEUP_EXT0) {
    Serial.println("[StickyHue] Top key pressed in sleep — verifying 2s hold to wake...");
    const uint32_t holdStart = millis();
    while (millis() - holdStart < WAKE_SLEEP_HOLD_MS) {
      if (digitalRead(PIN_KEY_WAKE) == HIGH) {
        Serial.println("[StickyHue] Released before 2s — returning to deep sleep.");
        esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(PIN_KEY_WAKE), 0);
        Serial.flush();
        esp_deep_sleep_start();
      }
      delay(15);
    }
    // Confirmed 2s hold -> wake chirp & guard release so loop() won't re-sleep
    tactileClick();
    g_wakeBtnWaitRelease = true;
    Serial.println("[StickyHue] 2s wake confirmed!");
  }

  Serial.println("\n[StickyHue] Booting SeeedStudio reTerminal Sticky...");

  // Load persisted Wi-Fi, Hue credentials, touch rotation, and Wake Room from NVS
  int8_t savedTouchRot = -1;
  g_prefs.begin("stickyhue", false);
  g_wifiSsid = g_prefs.isKey("wifi_ssid") ? g_prefs.getString("wifi_ssid", DEFAULT_WIFI_SSID) : String(DEFAULT_WIFI_SSID);
  g_wifiPass = g_prefs.isKey("wifi_pass") ? g_prefs.getString("wifi_pass", DEFAULT_WIFI_PASS) : String(DEFAULT_WIFI_PASS);
  g_bridgeIp = g_prefs.isKey("bridge_ip") ? g_prefs.getString("bridge_ip", DEFAULT_HUE_BRIDGE_IP) : String(DEFAULT_HUE_BRIDGE_IP);
  g_apiKey   = g_prefs.isKey("api_key")   ? g_prefs.getString("api_key", DEFAULT_HUE_API_KEY) : String(DEFAULT_HUE_API_KEY);
  if (g_prefs.isKey("touch_rot")) {
    savedTouchRot = g_prefs.getChar("touch_rot", -1);
  }
  // Respect DISPLAY_SLEEP_TIMEOUT_SEC from hue_config.h whenever re-flashed with a new compile-time value;
  // otherwise keep any on-device or Serial timeout override saved in NVS.
  const uint32_t compiledTimeoutSec = static_cast<uint32_t>(DISPLAY_SLEEP_TIMEOUT_SEC);
  if (g_prefs.isKey("sleep_sec") && g_prefs.getUInt("sleep_cfg_def", 0xFFFFFFFFUL) == compiledTimeoutSec) {
    g_sleepTimeoutMs = g_prefs.getUInt("sleep_sec", compiledTimeoutSec) * 1000UL;
  } else {
    g_sleepTimeoutMs = compiledTimeoutSec * 1000UL;
    g_prefs.putUInt("sleep_sec", compiledTimeoutSec);
    g_prefs.putUInt("sleep_cfg_def", compiledTimeoutSec);
  }
  if (!s_hasWakeRoom && g_prefs.isKey("wake_room")) {
    String savedWake = g_prefs.getString("wake_room", "");
    if (savedWake.length() > 0) {
      strncpy(s_wakeRoomGroupId, savedWake.c_str(), sizeof(s_wakeRoomGroupId) - 1);
      s_hasWakeRoom = true;
    }
  }
  g_prefs.end();

  Wire1.begin(PIN_SYS_SDA, PIN_SYS_SCL, 100000);
  // Power on EPD first so its boost converter surge finishes before GT911 touch initializes!
  g_epd.begin(wokeFromSleep);
  g_touch.begin(savedTouchRot);

  g_hue.configure(g_bridgeIp, g_apiKey);

  if (connectWifiFast() && g_hue.isConfigured()) {
    if (g_hue.syncAllRoomsAndScenes(g_rooms)) {
      Serial.printf("[StickyHue] Synced %u Hue rooms\n", (unsigned)g_rooms.size());
      if (PERSIST_WAKE_ROOM && s_hasWakeRoom) {
        int idx = findRoomIndexByGroupId(String(s_wakeRoomGroupId));
        if (idx >= 0) {
          g_activeRoomIdx = idx;
          g_screen = AppScreen::ROOM_CONTROL;
        }
      }
    } else {
      g_setupStatus = g_hue.lastError().length() ? g_hue.lastError() : ("Bridge unreachable at " + g_bridgeIp);
      g_screen = AppScreen::BRIDGE_SETUP;
    }
  } else {
    g_screen = AppScreen::BRIDGE_SETUP;
  }

  renderCurrentScreen(/*sleeping=*/false, /*forceFull=*/true);
  g_lastActivityMs = millis();
  Serial.printf("[StickyHue] Ready (auto-sleep %lus). Commands: touch diag | touch dump | touch watch | touch rot 0..7 | sleep | timeout <sec>\n",
                (unsigned long)(g_sleepTimeoutMs / 1000));
}

void loop() {
  handleSerialConfig();

  // 1. Top physical button (GPIO 4) — ALWAYS Wake / Sleep on 2-second continuous hold
  const bool wakePressed = (digitalRead(PIN_KEY_WAKE) == LOW);
  if (g_wakeBtnWaitRelease) {
    if (!wakePressed) {
      g_wakeBtnWaitRelease = false;
    }
  } else if (wakePressed) {
    if (g_wakeBtnPressStartMs == 0) {
      g_wakeBtnPressStartMs = millis();
      Serial.println("[Key] Top button (GPIO 4) pressed — hold 2s to sleep");
    }
    g_lastActivityMs = millis(); // Don't auto-sleep mid-press
    if (millis() - g_wakeBtnPressStartMs >= WAKE_SLEEP_HOLD_MS) {
      tactileClick();
      g_wakeBtnPressStartMs = 0;
      Serial.println("[Key] Top button 2s hold confirmed -> sleeping...");
      enterDeepSleep();
    }
  } else {
    g_wakeBtnPressStartMs = 0;
  }

  // 2. Check inactivity auto-sleep timer (do NOT auto-sleep while on Bridge Setup screen)
  if (g_sleepTimeoutMs > 0 &&
      g_screen != AppScreen::BRIDGE_SETUP &&
      (millis() - g_lastActivityMs >= g_sleepTimeoutMs)) {
    enterDeepSleep();
  }

  // 3. Side Volume Up (GPIO 5) / Down (GPIO 6) — Dimmer buttons when a room is selected
  if (digitalRead(PIN_KEY_UP) == LOW) {
    g_lastActivityMs = millis();
    if (g_screen == AppScreen::ROOM_CONTROL &&
        g_activeRoomIdx >= 0 &&
        g_activeRoomIdx < static_cast<int>(g_rooms.size())) {
      tactileClick();
      Serial.println("[Key] Vol+ (GPIO 5) -> Dim Up");
      g_hue.adjustBrightness(g_rooms[g_activeRoomIdx], BRIGHTNESS_STEP_PCT);
      renderCurrentScreen();
    } else {
      Serial.println("[Key] Vol+ (GPIO 5) pressed (select a room first to dim)");
    }
    delay(220);
  } else if (digitalRead(PIN_KEY_DOWN) == LOW) {
    g_lastActivityMs = millis();
    if (g_screen == AppScreen::ROOM_CONTROL &&
        g_activeRoomIdx >= 0 &&
        g_activeRoomIdx < static_cast<int>(g_rooms.size())) {
      tactileClick();
      Serial.println("[Key] Vol- (GPIO 6) -> Dim Down");
      g_hue.adjustBrightness(g_rooms[g_activeRoomIdx], -BRIGHTNESS_STEP_PCT);
      renderCurrentScreen();
    } else {
      Serial.println("[Key] Vol- (GPIO 6) pressed (select a room first to dim)");
    }
    delay(220);
  }

  // 4. Native GT911 Capacitive Touch polling
  int16_t tx = 0, ty = 0;
  if (g_touch.pollTap(tx, ty)) {
    g_lastActivityMs = millis();
    tactileClick();

    if (g_screen == AppScreen::ROOMS_GRID) {
      const int totalPages = max(1, static_cast<int>((g_rooms.size() + 5) / 6));
      if (ty >= 700 && tx < 320) {
        g_screen = AppScreen::BRIDGE_SETUP;
        renderCurrentScreen();
      } else if (ty >= 700 && tx >= 320) {
        renderCurrentScreen(false, /*forceFull=*/true);
      } else if (totalPages > 1 && ty >= 580 && ty < 660) {
        if (tx < 190 && g_roomPage > 0) {
          g_roomPage--;
          renderCurrentScreen();
        } else if (tx > 290 && g_roomPage < totalPages - 1) {
          g_roomPage++;
          renderCurrentScreen();
        }
      } else if (ty >= 94 && ty < 576) {
        int col = (tx < EPD_WIDTH / 2) ? 0 : 1;
        int row = (ty - 98) / 160;
        if (row >= 0 && row < 3) {
          int idx = g_roomPage * 6 + row * 2 + col;
          if (idx >= 0 && idx < static_cast<int>(g_rooms.size())) {
            Serial.printf("[StickyHue] Selected room #%d: %s\n", idx, g_rooms[idx].name.c_str());
            g_activeRoomIdx = idx;
            saveWakeRoom(g_rooms[idx].groupId);
            g_hue.syncRoomBeforeAction(g_rooms[idx]);
            g_screen = AppScreen::ROOM_CONTROL;
            renderCurrentScreen();
          }
        }
      }
    } else if (g_screen == AppScreen::ROOM_CONTROL &&
               g_activeRoomIdx >= 0 &&
               g_activeRoomIdx < static_cast<int>(g_rooms.size())) {
      auto& room = g_rooms[g_activeRoomIdx];
      if (UiRenderer::RECT_BACK_BTN.contains(tx, ty)) {
        Serial.println("[UI] < Rooms tapped");
        g_screen = AppScreen::ROOMS_GRID;
        renderCurrentScreen();
      } else if (UiRenderer::RECT_REFRESH.contains(tx, ty)) {
        Serial.println("[UI] Full refresh tapped");
        renderCurrentScreen(false, /*forceFull=*/true);
      } else if (UiRenderer::RECT_POWER_BTN.contains(tx, ty)) {
        Serial.printf("[UI] Room Power tapped (%s)\n", room.name.c_str());
        g_hue.toggleRoomPower(room);
        renderCurrentScreen();
      } else if (UiRenderer::RECT_SCENE_BTN.contains(tx, ty)) {
        Serial.printf("[UI] Hue Scene tapped (%s)\n", room.name.c_str());
        g_hue.cycleRoomScene(room);
        renderCurrentScreen();
      } else if (UiRenderer::RECT_DIM_DOWN.contains(tx, ty)) {
        Serial.printf("[UI] Dim - tapped (%s)\n", room.name.c_str());
        g_hue.adjustBrightness(room, -BRIGHTNESS_STEP_PCT);
        renderCurrentScreen();
      } else if (UiRenderer::RECT_DIM_UP.contains(tx, ty)) {
        Serial.printf("[UI] Dim + tapped (%s)\n", room.name.c_str());
        g_hue.adjustBrightness(room, BRIGHTNESS_STEP_PCT);
        renderCurrentScreen();
      } else if (UiRenderer::RECT_DIM_SLIDER.contains(tx, ty)) {
        uint8_t pct = map(tx, UiRenderer::RECT_DIM_SLIDER.x,
                          UiRenderer::RECT_DIM_SLIDER.x + UiRenderer::RECT_DIM_SLIDER.w, 5, 100);
        Serial.printf("[UI] Dim slider tapped (%s -> %u%%)\n", room.name.c_str(), pct);
        g_hue.syncRoomBeforeAction(room);
        g_hue.setBrightness(room, pct);
        renderCurrentScreen();
      } else {
        Serial.printf("[UI] Tap (%d,%d) missed Room Control buttons (try 'touch rot 0..7')\n", tx, ty);
      }
    } else if (g_screen == AppScreen::BRIDGE_SETUP) {
      static constexpr uint32_t TIMEOUT_PRESETS[] = { 0, 15, 30, 60, 120, 300 };
      static constexpr int NUM_PRESETS = sizeof(TIMEOUT_PRESETS) / sizeof(TIMEOUT_PRESETS[0]);
      if (ty >= 340 && ty <= 418) {
        Serial.println("[UI] Authenticate & Sync tapped");
        if (connectWifiFast() && g_hue.syncAllRoomsAndScenes(g_rooms)) {
          g_screen = AppScreen::ROOMS_GRID;
          renderCurrentScreen(false, true);
        } else {
          g_setupStatus = g_hue.lastError().length() ? g_hue.lastError() : ("Bridge unreachable at " + g_bridgeIp);
          renderCurrentScreen(false, false);
        }
      } else if (UiRenderer::RECT_TIMEOUT_DOWN.contains(tx, ty) || UiRenderer::RECT_TIMEOUT_UP.contains(tx, ty)) {
        const uint32_t curSec = g_sleepTimeoutMs / 1000UL;
        int curIdx = 2; // default 30s
        for (int i = 0; i < NUM_PRESETS; ++i) {
          if (TIMEOUT_PRESETS[i] >= curSec) { curIdx = i; break; }
        }
        if (UiRenderer::RECT_TIMEOUT_DOWN.contains(tx, ty)) {
          curIdx = (curIdx > 0) ? (curIdx - 1) : (NUM_PRESETS - 1);
        } else {
          curIdx = (curIdx + 1) % NUM_PRESETS;
        }
        saveSleepTimeoutSec(TIMEOUT_PRESETS[curIdx]);
        Serial.printf("[UI] Display Sleep Timeout -> %lu s\n", (unsigned long)TIMEOUT_PRESETS[curIdx]);
        renderCurrentScreen(false, false);
      } else if (ty < 80 && !g_rooms.empty()) {
        Serial.println("[UI] < Setup back tapped");
        g_screen = AppScreen::ROOMS_GRID;
        renderCurrentScreen();
      }
    }
  }

  delay(15);
}
