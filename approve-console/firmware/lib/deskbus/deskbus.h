#pragma once
// Shared by both boards: Wi-Fi, OTA updates, and JSON calls to deskd on the Mac.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace deskbus {
// Connects Wi-Fi (non-blocking after the first 15 s), starts OTA as <hostname>.local
void begin(const char* hostname);
// Call every loop(): OTA, Wi-Fi reconnect.
void loop();
bool online();
// GET http://DESKD_HOST:DESKD_PORT<path> and parse JSON. false on any error.
bool get(const String& path, JsonDocument& out);
// POST JSON body. false on any error or non-2xx.
bool post(const String& path, const JsonDocument& body);
// For the screen: "192.168.1.23" or "no wifi"
String ip();
}
