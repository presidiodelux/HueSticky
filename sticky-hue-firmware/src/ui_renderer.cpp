#include "ui_renderer.h"
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>

// Out-of-class definitions required by C++11/14 (xtensa-esp32s3 GCC 8.4.0) when ODR-used
constexpr TouchRect UiRenderer::RECT_BACK_BTN;
constexpr TouchRect UiRenderer::RECT_REFRESH;
constexpr TouchRect UiRenderer::RECT_POWER_BTN;
constexpr TouchRect UiRenderer::RECT_SCENE_BTN;
constexpr TouchRect UiRenderer::RECT_DIM_DOWN;
constexpr TouchRect UiRenderer::RECT_DIM_SLIDER;
constexpr TouchRect UiRenderer::RECT_DIM_UP;
constexpr TouchRect UiRenderer::RECT_TIMEOUT_DOWN;
constexpr TouchRect UiRenderer::RECT_TIMEOUT_UP;

void UiRenderer::drawStatusBar(Adafruit_GFX& g,
                               const String& title,
                               uint8_t batteryPct,
                               bool sleeping,
                               uint32_t sleepTimeoutSec) {
  g.fillScreen(COLOR_INK_BG);
  g.setTextColor(COLOR_INK_FG);
  g.setFont(&FreeSansBold12pt7b);
  g.setCursor(28, 52);
  g.print(title);

  g.setFont(&FreeSans9pt7b);
  String rightText;
  if (sleeping) {
    rightText = "Sleeping...zzz  " + String(batteryPct) + "%";
  } else if (sleepTimeoutSec == 0) {
    rightText = "Awake  " + String(batteryPct) + "%";
  } else {
    rightText = "Sleep " + String(sleepTimeoutSec) + "s  " + String(batteryPct) + "%";
  }
  int16_t bx = 0, by = 0;
  uint16_t bw = 0, bh = 0;
  g.getTextBounds(rightText, 0, 50, &bx, &by, &bw, &bh);
  int16_t rx = EPD_WIDTH - 24 - static_cast<int16_t>(bw);
  if (rx < 180) rx = 180;
  g.setCursor(rx, 50);
  g.print(rightText);

  g.drawFastHLine(24, 78, EPD_WIDTH - 48, COLOR_INK_FG);
}

void UiRenderer::drawRoomsScreen(Adafruit_GFX& g,
                                 const std::vector<HueRoomState>& rooms,
                                 const String& wakeRoomId,
                                 uint8_t batteryPct,
                                 bool sleeping,
                                 int page,
                                 uint32_t sleepTimeoutSec) {
  const int perPage = 6;
  const int totalPages = max(1, static_cast<int>((rooms.size() + perPage - 1) / perPage));
  const int safePage = constrain(page, 0, totalPages - 1);
  String title = (totalPages > 1)
      ? ("StickyHue " + String(safePage + 1) + "/" + String(totalPages))
      : String("StickyHue");
  drawStatusBar(g, title, batteryPct, sleeping, sleepTimeoutSec);

  const int cols = 2;
  const int cardW = 204;
  const int cardH = 144;
  const int startX = 28;
  const int startY = 98;
  const int gapX = 16;
  const int gapY = 16;

  const size_t firstIdx = static_cast<size_t>(safePage * perPage);
  for (int slot = 0; slot < perPage; ++slot) {
    const size_t idx = firstIdx + static_cast<size_t>(slot);
    if (idx >= rooms.size()) break;

    const int col = slot % cols;
    const int row = slot / cols;
    const int x = startX + col * (cardW + gapX);
    const int y = startY + row * (cardH + gapY);
    const auto& room = rooms[idx];

    // High-contrast dark-mode card: double outline when room is ON
    g.drawRoundRect(x, y, cardW, cardH, 14, COLOR_INK_FG);
    if (room.isOn) {
      g.drawRoundRect(x + 2, y + 2, cardW - 4, cardH - 4, 12, COLOR_INK_FG);
    }

    g.setTextColor(COLOR_INK_FG);
    g.setFont(&FreeSansBold12pt7b);
    g.setCursor(x + 18, y + 46);
    g.print(room.name.substring(0, 12));

    g.setFont(&FreeSans9pt7b);
    g.setCursor(x + 18, y + 84);
    if (room.isOn) {
      g.print("ON  -  " + String(room.brightnessPct) + "%");
    } else {
      g.print("OFF");
    }

    if (room.groupId == wakeRoomId) {
      g.setCursor(x + 18, y + 120);
      g.print("WAKE ROOM");
    }
  }

  // Pagination bar when Bridge has more than 6 rooms
  if (!sleeping && totalPages > 1) {
    g.drawRoundRect(28, 586, 136, 58, 12, COLOR_INK_FG);
    g.setFont(&FreeSansBold12pt7b);
    g.setCursor(52, 623);
    g.print("< Prev");

    g.setFont(&FreeSans9pt7b);
    g.setCursor(196, 622);
    g.print("Page " + String(safePage + 1) + "/" + String(totalPages));

    g.drawRoundRect(316, 586, 136, 58, 12, COLOR_INK_FG);
    g.setFont(&FreeSansBold12pt7b);
    g.setCursor(344, 623);
    g.print("Next >");
  }

  if (sleeping) {
    // Prominent sleep banner on bottom bar
    g.drawRoundRect(28, 700, 424, 68, 12, COLOR_INK_FG);
    g.drawRoundRect(30, 702, 420, 64, 10, COLOR_INK_FG);
    g.setFont(&FreeSansBold12pt7b);
    g.setCursor(54, 742);
    g.print("Sleeping...zzz");
    g.setFont(&FreeSans9pt7b);
    g.setCursor(256, 742);
    g.print("Hold top 2s");
  } else {
    // Bottom Bridge Setup & Full Refresh bar
    g.drawRoundRect(28, 700, 288, 68, 12, COLOR_INK_FG);
    g.setFont(&FreeSansBold12pt7b);
    g.setCursor(74, 742);
    g.print("Bridge Setup");

    g.drawRoundRect(332, 700, 120, 68, 12, COLOR_INK_FG);
    g.setCursor(352, 742);
    g.print("Clean");
  }
}

void UiRenderer::drawRoomControlScreen(Adafruit_GFX& g,
                                       const HueRoomState& room,
                                       uint8_t batteryPct,
                                       bool isWakeRoom,
                                       bool sleeping,
                                       uint32_t sleepTimeoutSec) {
  drawStatusBar(g, "< Rooms", batteryPct, sleeping, sleepTimeoutSec);

  // Room Heading
  g.setTextColor(COLOR_INK_FG);
  g.setFont(&FreeSansBold18pt7b);
  g.setCursor(28, 126);
  g.print(room.name);

  g.setFont(&FreeSans9pt7b);
  g.setCursor(28, 152);
  g.print(isWakeRoom ? "Active Wake Room  -  Synced" : "Synced");

  // 1. Hue Remote Button: ROOM POWER
  if (room.isOn) {
    g.fillRoundRect(RECT_POWER_BTN.x, RECT_POWER_BTN.y, RECT_POWER_BTN.w, RECT_POWER_BTN.h, 18, COLOR_INK_FG);
    g.setTextColor(COLOR_INK_BG);
  } else {
    g.drawRoundRect(RECT_POWER_BTN.x, RECT_POWER_BTN.y, RECT_POWER_BTN.w, RECT_POWER_BTN.h, 18, COLOR_INK_FG);
    g.drawRoundRect(RECT_POWER_BTN.x + 2, RECT_POWER_BTN.y + 2, RECT_POWER_BTN.w - 4, RECT_POWER_BTN.h - 4, 16, COLOR_INK_FG);
    g.setTextColor(COLOR_INK_FG);
  }
  g.setFont(&FreeSansBold18pt7b);
  g.setCursor(58, RECT_POWER_BTN.y + 72);
  g.print("Room Power");
  g.setFont(&FreeSansBold12pt7b);
  g.setCursor(58, RECT_POWER_BTN.y + 118);
  g.print(room.isOn ? "LIGHTS ON  (Tap to turn off)" : "LIGHTS OFF  (Tap to turn on)");

  // 2. Hue Remote Button: HUE SCENE
  g.setTextColor(COLOR_INK_FG);
  g.drawRoundRect(RECT_SCENE_BTN.x, RECT_SCENE_BTN.y, RECT_SCENE_BTN.w, RECT_SCENE_BTN.h, 18, COLOR_INK_FG);
  g.drawRoundRect(RECT_SCENE_BTN.x + 2, RECT_SCENE_BTN.y + 2, RECT_SCENE_BTN.w - 4, RECT_SCENE_BTN.h - 4, 16, COLOR_INK_FG);
  g.setFont(&FreeSansBold18pt7b);
  g.setCursor(58, RECT_SCENE_BTN.y + 68);
  g.print("Hue Scene");

  g.setFont(&FreeSansBold12pt7b);
  g.setCursor(58, RECT_SCENE_BTN.y + 118);
  if (!room.scenes.empty()) {
    const auto& sc = room.scenes[room.activeSceneIdx % room.scenes.size()];
    g.print(sc.name + "  (" + String(room.activeSceneIdx + 1) + "/" + String(room.scenes.size()) + ")");
  } else {
    g.print("No Bridge Scenes");
  }

  // 3. BRIGHTNESS UP / DOWN SLIDER
  g.setFont(&FreeSansBold12pt7b);
  g.setCursor(28, 544);
  g.print("Brightness   " + String(room.isOn ? room.brightnessPct : 0) + "%");

  // Dim Down (-)
  g.drawRoundRect(RECT_DIM_DOWN.x, RECT_DIM_DOWN.y, RECT_DIM_DOWN.w, RECT_DIM_DOWN.h, 16, COLOR_INK_FG);
  g.setFont(&FreeSansBold18pt7b);
  g.setCursor(RECT_DIM_DOWN.x + 44, RECT_DIM_DOWN.y + 92);
  g.print("-");

  // Segmented E-Ink Brightness Track (10 crisp blocks, zero dithering ghosting)
  g.drawRoundRect(RECT_DIM_SLIDER.x, RECT_DIM_SLIDER.y, RECT_DIM_SLIDER.w, RECT_DIM_SLIDER.h, 16, COLOR_INK_FG);
  const int filledBars = room.isOn ? ((room.brightnessPct + 5) / 10) : 0;
  for (int b = 0; b < 10; ++b) {
    const int barX = RECT_DIM_SLIDER.x + 16 + b * 15;
    const int barH = 26 + b * 8;
    const int barY = RECT_DIM_SLIDER.y + RECT_DIM_SLIDER.h - 22 - barH;
    if (b < filledBars) {
      g.fillRect(barX, barY, 10, barH, COLOR_INK_FG);
    } else {
      g.drawRect(barX, barY, 10, barH, COLOR_INK_FG);
    }
  }

  // Brighten Up (+)
  g.drawRoundRect(RECT_DIM_UP.x, RECT_DIM_UP.y, RECT_DIM_UP.w, RECT_DIM_UP.h, 16, COLOR_INK_FG);
  g.setCursor(RECT_DIM_UP.x + 40, RECT_DIM_UP.y + 92);
  g.print("+");

  // Footer sleep / physical button note
  g.setFont(&FreeSans9pt7b);
  g.setCursor(28, 764);
  if (sleeping) {
    g.print("Sleeping...zzz  -  Hold top key 2s to wake");
  } else {
    g.print("Vol +/-: Dim room  |  Hold top 2s: Sleep");
  }
}

void UiRenderer::drawSetupScreen(Adafruit_GFX& g,
                                 const String& bridgeIp,
                                 const String& apiKey,
                                 uint8_t activeField,
                                 const String& statusMsg,
                                 bool sleeping,
                                 uint32_t sleepTimeoutSec) {
  drawStatusBar(g, "< Setup", 100, sleeping, sleepTimeoutSec);

  g.setFont(&FreeSansBold12pt7b);
  g.setCursor(28, 126);
  g.print("Hue Bridge Local IP");
  g.drawRoundRect(28, 140, 424, 60, 10, COLOR_INK_FG);
  if (activeField == 0) g.drawRoundRect(30, 142, 420, 56, 8, COLOR_INK_FG);
  g.setCursor(44, 178);
  g.print(bridgeIp);

  g.setCursor(28, 240);
  g.print("Hue API Key");
  g.drawRoundRect(28, 254, 424, 60, 10, COLOR_INK_FG);
  if (activeField == 1) g.drawRoundRect(30, 256, 420, 56, 8, COLOR_INK_FG);
  g.setCursor(44, 292);
  g.print(apiKey.length() > 22 ? apiKey.substring(0, 22) + "..." : apiKey);

  g.fillRoundRect(28, 344, 424, 68, 12, COLOR_INK_FG);
  g.setTextColor(COLOR_INK_BG);
  g.setCursor(116, 386);
  g.print("Authenticate & Sync");

  g.setTextColor(COLOR_INK_FG);
  g.setFont(&FreeSans9pt7b);
  g.setCursor(28, 444);
  g.print(statusMsg);

  // On-Display Configurable Sleep Timeout (defaults from DISPLAY_SLEEP_TIMEOUT_SEC in hue_config.h)
  g.setFont(&FreeSansBold12pt7b);
  g.setCursor(28, 514);
  g.print("Display Sleep Timeout");

  g.drawRoundRect(RECT_TIMEOUT_DOWN.x, RECT_TIMEOUT_DOWN.y, RECT_TIMEOUT_DOWN.w, RECT_TIMEOUT_DOWN.h, 12, COLOR_INK_FG);
  g.setCursor(RECT_TIMEOUT_DOWN.x + 40, RECT_TIMEOUT_DOWN.y + 39);
  g.print("-");

  g.drawRoundRect(136, 534, 208, 58, 12, COLOR_INK_FG);
  String timeoutLabel = (sleepTimeoutSec == 0) ? String("Always On") : (String(sleepTimeoutSec) + " sec");
  int16_t tbx = 0, tby = 0;
  uint16_t tbw = 0, tbh = 0;
  g.getTextBounds(timeoutLabel, 0, 572, &tbx, &tby, &tbw, &tbh);
  g.setCursor(240 - static_cast<int16_t>(tbw / 2), 572);
  g.print(timeoutLabel);

  g.drawRoundRect(RECT_TIMEOUT_UP.x, RECT_TIMEOUT_UP.y, RECT_TIMEOUT_UP.w, RECT_TIMEOUT_UP.h, 12, COLOR_INK_FG);
  g.setCursor(RECT_TIMEOUT_UP.x + 38, RECT_TIMEOUT_UP.y + 39);
  g.print("+");

  g.setFont(&FreeSans9pt7b);
  g.setCursor(28, 634);
  g.print("USB Serial (115200): wifi <ssid> <pass>");
  g.setCursor(28, 662);
  g.print("hue <ip> <key> | timeout <sec> | touch rot 0..7");

  if (sleeping) {
    g.setCursor(28, 764);
    g.print("Sleeping...zzz  -  Hold top key 2s to wake");
  }
}
