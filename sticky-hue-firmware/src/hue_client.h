#pragma once
#include <Arduino.h>
#include <vector>

struct HueSceneInfo {
  String id;
  String name;
};

struct HueRoomState {
  String groupId;
  String name;
  bool isOn = false;
  uint8_t brightnessPct = 50; // Normalized 1..100
  int activeSceneIdx = 0;
  std::vector<HueSceneInfo> scenes;
};

class HueClient {
public:
  void configure(const String& bridgeIp, const String& apiKey);
  bool isConfigured() const;

  // Fetches all rooms (groups of type "Room"/"Zone") and seamlessly binds
  // all existing bridge lighting scenes to their matching room group IDs.
  // Uses HTTPS (TLS) with 3-attempt exponential backoff.
  bool syncAllRoomsAndScenes(std::vector<HueRoomState>& roomsOut);

  // CRITICAL: Pre-keypress authoritative sync.
  // Queries GET /api/<key>/groups/<groupId> immediately before computing any
  // toggle, scene cycle, or brightness delta to avoid outdated state issues.
  bool syncRoomBeforeAction(HueRoomState& room);

  // High-level Hue Remote actions (all execute pre-keypress sync first)
  bool toggleRoomPower(HueRoomState& room);
  bool cycleRoomScene(HueRoomState& room);
  bool adjustBrightness(HueRoomState& room, int8_t deltaPct);
  bool setBrightness(HueRoomState& room, uint8_t targetPct);

  // Verifies IP + API key during Setup screen authentication
  bool testConnection();

  const String& lastError() const { return m_lastError; }

private:
  String m_bridgeIp;
  String m_apiKey;
  String m_lastError;

  bool putGroupAction(const String& groupId, const String& jsonPayload);
  static uint8_t bri254ToPct(int bri254);
  static uint8_t pctToBri254(uint8_t pct);
};
