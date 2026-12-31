#include "deskbus.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <HTTPClient.h>
#include "secrets.h"

namespace deskbus {

static WiFiClient client;          // reused: keep-alive avoids a new TCP connect per poll
static String base;
static uint32_t lastReconnect = 0;

static void resolveBase() {
  String host = DESKD_HOST;
  if (host.endsWith(".local")) {   // ESP32 can't resolve .local through normal DNS
    IPAddress ip = MDNS.queryHost(host.substring(0, host.length() - 6), 2000);
    if (ip != IPAddress(0, 0, 0, 0)) host = ip.toString();
  }
  base = "http://" + host + ":" + String(DESKD_PORT);
}

void begin(const char* hostname) {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(hostname);
  WiFi.setSleep(false);            // modem sleep adds 100+ ms latency to every poll
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 15000) delay(200);
  MDNS.begin(hostname);
  ArduinoOTA.setHostname(hostname);
  ArduinoOTA.setPassword(OTA_PASS);
  ArduinoOTA.begin();
  resolveBase();
  Serial.printf("[deskbus] %s ip=%s deskd=%s\n", hostname, ip().c_str(), base.c_str());
}

void loop() {
  ArduinoOTA.handle();
  if (WiFi.status() != WL_CONNECTED && millis() - lastReconnect > 10000) {
    lastReconnect = millis();
    WiFi.reconnect();
  }
  static bool wasOnline = false;
  if (online() && !wasOnline) resolveBase();   // DHCP may have changed things
  wasOnline = online();
}

bool online() { return WiFi.status() == WL_CONNECTED; }

String ip() { return online() ? WiFi.localIP().toString() : String("no wifi"); }

bool get(const String& path, JsonDocument& out) {
  if (!online()) return false;
  HTTPClient http;
  http.setReuse(true);
  http.setTimeout(1500);
  http.setConnectTimeout(1000);
  if (!http.begin(client, base + path)) return false;
  http.addHeader("X-Desk-Token", DESKD_TOKEN);
  int code = http.GET();
  bool ok = false;
  if (code == 200) ok = !deserializeJson(out, http.getString());
  http.end();
  return ok;
}

bool post(const String& path, const JsonDocument& body) {
  if (!online()) return false;
  HTTPClient http;
  http.setTimeout(1500);
  http.setConnectTimeout(1000);
  if (!http.begin(client, base + path)) return false;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Desk-Token", DESKD_TOKEN);
  String s;
  serializeJson(body, s);
  int code = http.POST(s);
  http.end();
  return code >= 200 && code < 300;
}

}  // namespace deskbus
