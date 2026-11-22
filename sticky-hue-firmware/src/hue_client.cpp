#include "hue_client.h"
#include "hue_config.h"
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

void HueClient::configure(const String& bridgeIp, const String& apiKey) {
  m_bridgeIp = bridgeIp;
  m_apiKey = apiKey;
  m_lastError = "";
}

bool HueClient::isConfigured() const {
  return m_bridgeIp.length() >= 7 && m_apiKey.length() >= 10;
}

uint8_t HueClient::bri254ToPct(int bri254) {
  if (bri254 <= 1) return 1;
  if (bri254 >= 254) return 100;
  return static_cast<uint8_t>((bri254 * 100 + 127) / 254);
}

uint8_t HueClient::pctToBri254(uint8_t pct) {
  if (pct <= 1) return 1;
  if (pct >= 100) return 254;
  return static_cast<uint8_t>((pct * 254 + 50) / 100);
}

bool HueClient::testConnection() {
  if (!isConfigured()) {
    m_lastError = "Bridge IP or API key missing";
    return false;
  }
  WiFiClientSecure client;
  client.setInsecure(); // Hue Bridge uses a local self-signed TLS certificate
  HTTPClient http;
  http.useHTTP10(true); // Disables chunked encoding for reliable JSON parsing
  http.setReuse(false);
  http.setTimeout(5000);

  String url = "https://" + m_bridgeIp + "/api/" + m_apiKey + "/config";
  if (!http.begin(client, url)) {
    m_lastError = "HTTPS begin failed";
    return false;
  }
  int code = http.GET();
  String body = (code == 200) ? http.getString() : String("");
  http.end();
  Serial.printf("[Hue] GET /config (HTTPS) -> HTTP %d\n", code);
  if (code == 200 && body.indexOf("bridgeid") >= 0) {
    m_lastError = "";
    return true;
  }
  m_lastError = "HTTPS /config failed (HTTP " + String(code) + ")";
  return false;
}

bool HueClient::syncAllRoomsAndScenes(std::vector<HueRoomState>& roomsOut) {
  if (!isConfigured()) {
    m_lastError = "Bridge IP or API key missing";
    return false;
  }

  constexpr int MAX_RETRIES = 3;
  uint32_t backoffMs = 500;

  for (int attempt = 0; attempt <= MAX_RETRIES; ++attempt) {
    if (attempt > 0) {
      Serial.printf("[Hue] Retry %d/%d in %lu ms...\n",
                    attempt, MAX_RETRIES, (unsigned long)backoffMs);
      delay(backoffMs);
      backoffMs *= 2;
    }

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.useHTTP10(true);
    http.setReuse(false);
    http.setTimeout(6000);

    // 1. Fetch all Hue groups (Rooms & Zones) over HTTPS
    String groupsUrl = "https://" + m_bridgeIp + "/api/" + m_apiKey + "/groups";
    if (!http.begin(client, groupsUrl)) {
      m_lastError = "HTTPS begin failed";
      continue;
    }
    int code = http.GET();
    if (code != 200) {
      Serial.printf("[Hue] GET /groups (HTTPS) failed -> HTTP %d (%s)\n",
                    code, http.errorToString(code).c_str());
      m_lastError = "HTTP " + String(code) + " from " + m_bridgeIp;
      http.end();
      continue;
    }

    String groupsBody = http.getString();
    http.end();

    JsonDocument groupsDoc;
    DeserializationError err = deserializeJson(groupsDoc, groupsBody);
    if (err) {
      Serial.printf("[Hue] /groups JSON error: %s\n", err.c_str());
      m_lastError = String("JSON parse error: ") + err.c_str();
      continue;
    }

    // Check for Hue API error array: [{"error":{"description":"unauthorized user"}}]
    if (groupsDoc.is<JsonArray>()) {
      const char* desc = groupsDoc[0]["error"]["description"] | "Bridge rejected API key";
      Serial.printf("[Hue] Bridge API error: %s\n", desc);
      m_lastError = String("Hue error: ") + desc;
      return false; // Auth error — no point retrying
    }

    roomsOut.clear();
    for (JsonPair kv : groupsDoc.as<JsonObject>()) {
      JsonObject grp = kv.value().as<JsonObject>();
      const char* type = grp["type"] | "";
      if (strcmp(type, "Room") != 0 && strcmp(type, "Zone") != 0) {
        continue;
      }

      HueRoomState room;
      room.groupId = kv.key().c_str();
      room.name = grp["name"] | "Room";
      room.isOn = grp["state"]["any_on"] | grp["action"]["on"] | false;
      room.brightnessPct = bri254ToPct(grp["action"]["bri"] | 127);
      roomsOut.push_back(room);
    }

    // 2. Fetch existing bridge scenes & attach each scene to its room groupId
    WiFiClientSecure scenesClient;
    scenesClient.setInsecure();
    HTTPClient scenesHttp;
    scenesHttp.useHTTP10(true);
    scenesHttp.setReuse(false);
    scenesHttp.setTimeout(6000);

    String scenesUrl = "https://" + m_bridgeIp + "/api/" + m_apiKey + "/scenes";
    if (scenesHttp.begin(scenesClient, scenesUrl)) {
      int scCode = scenesHttp.GET();
      if (scCode == 200) {
        String scenesBody = scenesHttp.getString();
        JsonDocument filter;
        filter["*"]["name"] = true;
        filter["*"]["group"] = true;
        filter["*"]["type"] = true;

        JsonDocument scenesDoc;
        if (!deserializeJson(scenesDoc, scenesBody, DeserializationOption::Filter(filter))) {
          for (JsonPair kv : scenesDoc.as<JsonObject>()) {
            JsonObject sc = kv.value().as<JsonObject>();
            const char* groupId = sc["group"] | "";
            if (strlen(groupId) == 0) continue;

            for (auto& room : roomsOut) {
              if (room.groupId == groupId) {
                HueSceneInfo info;
                info.id = kv.key().c_str();
                info.name = sc["name"] | "Scene";
                room.scenes.push_back(info);
                break;
              }
            }
          }
        }
      } else {
        Serial.printf("[Hue] GET /scenes -> HTTP %d (continuing without scenes)\n", scCode);
      }
      scenesHttp.end();
    }

    if (!roomsOut.empty()) {
      m_lastError = "";
      return true;
    }
    m_lastError = "No Hue Rooms/Zones found on Bridge";
    return false;
  }

  return false;
}

bool HueClient::syncRoomBeforeAction(HueRoomState& room) {
  if (!PRE_KEYPRESS_SYNC_ENABLED || !isConfigured()) return true;

  String url = "https://" + m_bridgeIp + "/api/" + m_apiKey + "/groups/" + room.groupId;
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (attempt > 0) {
      delay(attempt * 140);
    }
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.useHTTP10(true);
    http.setReuse(false);
    http.setTimeout(4000);

    if (!http.begin(client, url)) continue;
    int code = http.GET();
    if (code != 200) {
      Serial.printf("[Hue] Pre-sync GET /groups/%s -> HTTP %d (try %d/3)\n",
                    room.groupId.c_str(), code, attempt + 1);
      http.end();
      continue;
    }

    String body = http.getString();
    http.end();

    JsonDocument filter;
    filter["state"]["any_on"] = true;
    filter["action"]["on"] = true;
    filter["action"]["bri"] = true;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
    if (err) return false;

    room.isOn = doc["state"]["any_on"] | doc["action"]["on"] | room.isOn;
    if (!doc["action"]["bri"].isNull()) {
      room.brightnessPct = bri254ToPct(doc["action"]["bri"].as<int>());
    }
    return true;
  }
  return false;
}

bool HueClient::putGroupAction(const String& groupId, const String& jsonPayload) {
  String url = "https://" + m_bridgeIp + "/api/" + m_apiKey + "/groups/" + groupId + "/action";
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (attempt > 0) {
      delay(attempt * 140);
    }
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.useHTTP10(true);
    http.setReuse(false);
    http.setTimeout(4000);

    if (!http.begin(client, url)) continue;
    http.addHeader("Content-Type", "application/json");
    int code = http.PUT(jsonPayload);
    http.end();
    if (code >= 200 && code < 300) {
      return true;
    }
    Serial.printf("[Hue] PUT /groups/%s/action -> HTTP %d (try %d/3)\n",
                  groupId.c_str(), code, attempt + 1);
  }
  return false;
}

bool HueClient::toggleRoomPower(HueRoomState& room) {
  syncRoomBeforeAction(room);
  const bool nextOn = !room.isOn;
  String payload = nextOn ? "{\"on\":true}" : "{\"on\":false}";
  if (putGroupAction(room.groupId, payload)) {
    room.isOn = nextOn;
    Serial.printf("[Hue] Power (%s) -> %s\n", room.name.c_str(), nextOn ? "ON" : "OFF");
    return true;
  }
  return false;
}

bool HueClient::cycleRoomScene(HueRoomState& room) {
  syncRoomBeforeAction(room);
  if (room.scenes.empty()) {
    return toggleRoomPower(room);
  }
  // If the room was externally turned off, recall the current scene first;
  // otherwise advance cleanly to the next synced bridge scene.
  if (room.isOn) {
    room.activeSceneIdx = (room.activeSceneIdx + 1) % static_cast<int>(room.scenes.size());
  }
  const String& sceneId = room.scenes[room.activeSceneIdx].id;
  const String& sceneName = room.scenes[room.activeSceneIdx].name;
  String payload = "{\"on\":true,\"scene\":\"" + sceneId + "\"}";
  if (putGroupAction(room.groupId, payload)) {
    room.isOn = true;
    Serial.printf("[Hue] Scene (%s) -> %s\n", room.name.c_str(), sceneName.c_str());
    // Re-sync brightness settled by the recalled scene
    syncRoomBeforeAction(room);
    return true;
  }
  return false;
}

bool HueClient::adjustBrightness(HueRoomState& room, int8_t deltaPct) {
  syncRoomBeforeAction(room);
  int target = static_cast<int>(room.brightnessPct) + deltaPct;
  target = constrain(target, 1, 100);
  return setBrightness(room, static_cast<uint8_t>(target));
}

bool HueClient::setBrightness(HueRoomState& room, uint8_t targetPct) {
  uint8_t clamped = constrain(targetPct, 1, 100);
  uint8_t bri254 = pctToBri254(clamped);
  String payload = "{\"on\":true,\"bri\":" + String(bri254) + ",\"transitiontime\":2}";
  if (putGroupAction(room.groupId, payload)) {
    room.isOn = true;
    room.brightnessPct = clamped;
    Serial.printf("[Hue] Brightness (%s) -> %u%%\n", room.name.c_str(), clamped);
    return true;
  }
  return false;
}
