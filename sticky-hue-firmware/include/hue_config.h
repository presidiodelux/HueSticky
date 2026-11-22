#pragma once
#include <stdint.h>

// ============================================================================
// StickyHue Firmware Defaults (Overridable via On-Device Setup Screen & NVS)
// ============================================================================

#define DEFAULT_WIFI_SSID      "FillThisOut"
#define DEFAULT_WIFI_PASS      ""
#define DEFAULT_HUE_BRIDGE_IP  ""
#define DEFAULT_HUE_API_KEY    ""

// Display Inactivity Sleep Timeout (seconds; set to 0 to keep display awake)
#define DISPLAY_SLEEP_TIMEOUT_SEC  30

// Power & Deep Sleep Policy
constexpr uint32_t INACTIVITY_SLEEP_MS = static_cast<uint32_t>(DISPLAY_SLEEP_TIMEOUT_SEC) * 1000UL;
constexpr uint32_t WAKE_SLEEP_HOLD_MS  = 2000UL; // Top button 2s long press toggles wake/sleep
constexpr bool PERSIST_WAKE_ROOM       = true;

// E-Ink Anti-Ghosting Policy
constexpr uint8_t FULL_REFRESH_THRESHOLD = 6; // Force full LUT scrub every 6 partials

// Hue Control Tuning
constexpr uint8_t BRIGHTNESS_STEP_PCT    = 15;
constexpr bool PRE_KEYPRESS_SYNC_ENABLED = true;
constexpr bool BUZZER_CLICK_ENABLED      = true;

// Night Dark-Mode Palette (Inverted ePaper: minimizes nocturnal reflected glare)
constexpr uint16_t COLOR_INK_BG     = 0x0000; // True black pigment background
constexpr uint16_t COLOR_INK_FG     = 0xFFFF; // Crisp white foreground ink
