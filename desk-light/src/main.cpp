#include <Arduino.h>
#include <algorithm>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include "secrets.h"

// BOOT button = GPIO0 (LOW when pressed). Touch = GPIO4 (pin D4 / T0): touch the pin or a wire in it.
// The page gets live state over a WebSocket: pushed on every change, plus a heartbeat each second.
const int LED = 2, BTN = 0;
// touch-capable pins that are free on this board (GPIO0 = BOOT button, GPIO2 = LED are left out)
const int TP[] = {4, 13, 12, 14, 27, 33, 32, 15}; const int NT = 8;
float tBase[NT]; int tVal[NT]; bool tOn[NT]; int tLow[NT]; unsigned long tSince[NT]; float tAvg[NT]; int lastPin = -1;
unsigned long flashUntil = 0;
volatile bool dirty = true;
// Claude Code sessions, reported by hooks: GET /claude?s=<session>&st=working|waiting|done|end
enum CState { C_NONE, C_WORKING, C_DONE, C_WAITING };   // order = priority
struct CSess { char id[12]; CState st; unsigned long at; bool acked; };
CSess cs[8];
const char* CNAME[] = {"idle", "working", "done", "waiting"};
CState claudeNow() {   // most urgent un-acknowledged state across sessions; stale sessions drop out
  CState best = C_NONE;
  for (auto& c : cs) { if (!c.id[0]) continue;
    unsigned long age = millis() - c.at;
    if ((c.st == C_WORKING && age > 20UL * 60000) || (c.st == C_DONE && age > 30UL * 60000) || (c.st == C_WAITING && age > 60UL * 60000)) { c.id[0] = 0; continue; }
    if (!c.acked && c.st > best) best = c.st; }
  return best;
}
void claudeAck() { for (auto& c : cs) if (c.id[0] && (c.st == C_DONE || c.st == C_WAITING)) c.acked = true; dirty = true; }
int tHist[NT][5]; int tHi = 0;   // last 5 raw readings per pin: the median ignores noise spikes from loose wires
int med5(const int* a) { int b[5]; memcpy(b, a, sizeof b); std::sort(b, b + 5); return b[2]; }
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");
volatile int presses = 0, touches = 0;
bool btnDown = false, touched = false;
volatile bool ledManual = false;

const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><meta name=theme-color content="#0b0d12"><title>ESP32</title>
<style>
:root{--bg:#0b0d12;--card:#141821;--line:#262d3b;--text:#f2f4f8;--muted:#98a2b3;--on:#34d399;--blue:#60a5fa;--warn:#fbbf24}
*{box-sizing:border-box}body{font:16px/1.4 system-ui,sans-serif;background:var(--bg);color:var(--text);margin:0;padding:16px;max-width:520px;margin:auto}
header{display:flex;align-items:center;justify-content:space-between;margin:4px 0 14px}h1{font-size:22px;margin:0}
.st{font-size:13px;color:var(--muted);display:flex;align-items:center;gap:6px}.dot{width:9px;height:9px;border-radius:50%;background:var(--muted)}.live .dot{background:var(--on);box-shadow:0 0 0 4px #34d39933}.off .dot{background:var(--warn)}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}
.card{background:var(--card);border:1px solid var(--line);border-radius:16px;padding:16px;transition:background .12s,border-color .12s,transform .12s}
.tile{text-align:center;padding:20px 12px}.tile .ic{font-size:34px;line-height:1;filter:grayscale(1);opacity:.55;transition:all .12s}
.tile .nm{font-weight:700;margin-top:8px}.tile .sv{font-size:13px;color:var(--muted);margin-top:2px}.tile .n{font-size:30px;font-weight:800;font-variant-numeric:tabular-nums;margin-top:6px}
.card.act{background:#34d39922;border-color:var(--on)}.tile.act{background:#34d39922;border-color:var(--on);transform:scale(1.02)}.tile.act .ic{filter:none;opacity:1}.tile.act .sv{color:var(--on);font-weight:700}
.lbl{font-size:12px;color:var(--muted);text-transform:uppercase;letter-spacing:.06em}
.meter{position:relative;height:14px;background:var(--line);border-radius:7px;margin:10px 0 6px;overflow:visible}.meter i{position:absolute;left:0;top:0;bottom:0;background:var(--blue);border-radius:7px;transition:width .1s}
.meter.act i{background:var(--on)}.meter b{position:absolute;top:-4px;bottom:-4px;width:2px;background:var(--text);opacity:.7}
.row{display:flex;justify-content:space-between;align-items:center;gap:10px}.small{font-size:13px;color:var(--muted)}
.sw{appearance:none;width:56px;height:32px;border-radius:16px;background:var(--line);position:relative;cursor:pointer;transition:background .15s;flex:none}
.sw:after{content:"";position:absolute;top:3px;left:3px;width:26px;height:26px;border-radius:50%;background:#fff;transition:left .15s}.sw:checked{background:var(--on)}.sw:checked:after{left:27px}
ul{list-style:none;margin:8px 0 0;padding:0;max-height:180px;overflow:auto}li{display:flex;justify-content:space-between;padding:6px 0;border-top:1px solid var(--line);font-size:14px}li span{color:var(--muted);font-variant-numeric:tabular-nums}
button.link{background:none;border:0;color:var(--blue);font:inherit;font-size:13px;cursor:pointer;padding:4px}
.mt{margin-top:12px}
.pins{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;margin:10px 0 8px}.pin{background:#0f131b;border:1px solid var(--line);border-radius:10px;padding:8px 6px;text-align:center;transition:all .1s}
.pin b{display:block;font-size:15px}.pin .pb{height:6px;background:var(--line);border-radius:3px;margin-top:6px;overflow:hidden}.pin .pb i{display:block;height:100%;width:0;background:var(--blue)}
.pin.on{background:#34d39922;border-color:var(--on)}.pin.on .pb i{background:var(--on)}.pin span{font-size:11px;color:var(--muted)}
</style>
<header><h1>ESP32</h1><div class=st id=st><span class=dot></span><span id=stt>connecting…</span></div></header>
<div class=grid>
 <div class="card tile" id=bt><div class=ic>🔘</div><div class=nm>BOOT button</div><div class=sv id=bs>not pressed</div><div class=n id=bp>0</div><div class=small>presses</div></div>
 <div class="card tile" id=tt><div class=ic>👆</div><div class=nm>Touch pins</div><div class=sv id=ts>no touch</div><div class=n id=tc>0</div><div class=small>touches</div></div>
</div>
<div class="card mt"><div class=row><span class=lbl>Touch pins · touch any</span><span class=small id=lp></span></div><div class=pins id=pins></div>
 <div class=small>Bar = how strongly each pin feels you. Touch the metal pin, or a wire pushed into it.</div></div>
<div class="card mt" id=cc><div class=row><span class=lbl>Claude Code</span><span class=small id=cst>–</span></div><div class=small id=csl style="margin-top:6px">No sessions reported yet.</div>
 <div class=small style="margin-top:8px">LED: slow glow = working · fast double blink = needs you · solid = done. Touch any pin or press BOOT to clear.</div></div>
<div class="card mt row"><div><div style="font-weight:700">Board LED</div><div class=small id=ls>off</div></div><input type=checkbox class=sw id=led aria-label="Board LED"></div>
<div class="card mt"><div class=row><span class=lbl>Recent</span><button class=link id=rs>Reset counts</button></div><ul id=log><li><span>Nothing yet. Press BOOT or touch D4.</span></li></ul></div>
<div class="small mt" style="text-align:center" id=ft>–</div><div class="small" style="text-align:center" id=fw></div>
<script>
const $=id=>document.getElementById(id);let prev=null,want=null,ws=null,lastMsg=0;
function logEv(t){const l=$('log');if(l.dataset.e!=='1'){l.innerHTML='';l.dataset.e='1';}const li=document.createElement('li');li.innerHTML=t+'<span>'+new Date().toLocaleTimeString()+'</span>';l.prepend(li);while(l.children.length>30)l.lastChild.remove();}
function buzz(){try{navigator.vibrate&&navigator.vibrate(40);}catch(e){}}
function view(d){
 $('bt').classList.toggle('act',!!d.btn);$('bs').textContent=d.btn?'PRESSED':'not pressed';$('bp').textContent=d.presses;
 $('tt').classList.toggle('act',!!d.touched);$('ts').textContent=d.touched?'TOUCHED':'no touch';$('tc').textContent=d.touches;
 const P=$('pins');if(P.children.length!==d.pins.length)P.innerHTML=d.pins.map(p=>`<div class=pin id=p${p[0]}><b>D${p[0]}</b><div class=pb><i></i></div><span>–</span></div>`).join('');
 for(const [g,v,base,on] of d.pins){const el=$('p'+g);el.classList.toggle('on',!!on);const pct=Math.max(0,Math.min(100,100*(base-v)/(base*0.3)));el.querySelector('i').style.width=pct+'%';el.querySelector('span').textContent=v;}
 $('fw').textContent='Firmware built '+d.fw;
 const CL={working:'⚙️ working',waiting:'🙋 needs you',done:'✅ done',idle:'idle'};$('cst').textContent=CL[d.claude]||d.claude;$('cc').classList.toggle('act',d.claude==='waiting'||d.claude==='done');
 $('csl').innerHTML=d.sess.length?d.sess.map(([id,st,age,ack])=>`<div class=row><span>Session ${id}</span><span>${CL[st]}${ack?' (seen)':''} · ${age<60?age+' s':Math.floor(age/60)+' min'} ago</span></div>`).join(''):'No sessions reported yet.';
 if(prev&&d.claude!==prev.claude&&(d.claude==='waiting'||d.claude==='done')){logEv(d.claude==='waiting'?'🙋 Claude needs you':'✅ Claude finished');buzz();}
 $('lp').textContent=d.last>=0?'last: D'+d.last:'';
 if(want===null||!!d.manual===want){want=null;$('led').checked=!!d.manual;}$('ls').textContent=d.manual?'on':'off · lights while touched';
 $('ft').textContent='Wi-Fi '+d.rssi+' dBm · up '+fmt(d.up)+' · '+location.host;
 if(prev){if(d.presses>prev.presses){logEv('🔘 Button pressed');buzz();}if(d.touches>prev.touches){logEv('👆 Touched D'+d.last);buzz();}}
 prev=d;}
function fmt(s){return s<60?s+' s':s<3600?Math.floor(s/60)+' min':Math.floor(s/3600)+' h '+Math.floor(s%3600/60)+' min';}
function status(ok){const st=$('st');st.className='st '+(ok?'live':'off');$('stt').textContent=ok?'live':'board not reachable – retrying';}
function connect(){ws=new WebSocket('ws://'+location.host+'/ws');
 ws.onmessage=e=>{lastMsg=Date.now();const d=JSON.parse(e.data);if(d.ota){$('stt').textContent='updating firmware…';return;}status(true);view(d);};
 ws.onclose=()=>{status(false);setTimeout(connect,1000);};ws.onerror=()=>ws.close();}
setInterval(()=>{if(lastMsg&&Date.now()-lastMsg>3000)status(false);},1000);
function send(m){if(ws&&ws.readyState===1)ws.send(m);}
$('led').onchange=e=>{want=e.target.checked;send('led:'+(want?1:0));};
$('rs').onclick=()=>{send('reset');prev=null;const l=$('log');l.dataset.e='';l.innerHTML='<li><span>Counts reset.</span></li>';};
connect();
</script></html>)HTML";

String stateJson() {
  const char* why = "";
  String j = "{\"btn\":" + String(btnDown) + ",\"presses\":" + String(presses) + ",\"touched\":" + String(touched) + ",\"touches\":" + String(touches) +
    ",\"last\":" + String(lastPin) + ",\"led\":" + String((int)(ledManual || claudeNow() != C_NONE)) + ",\"manual\":" + String((int)ledManual) + ",\"ledWhy\":\"" + why + "\",\"rssi\":" + String(WiFi.RSSI()) +
    ",\"up\":" + String(millis() / 1000) + ",\"fw\":\"" __DATE__ " " __TIME__ "\"" + ",\"pins\":[";
  for (int i = 0; i < NT; i++) j += String(i ? "," : "") + "[" + TP[i] + "," + tVal[i] + "," + (int)tBase[i] + "," + (int)tOn[i] + "]";
  j += "],\"claude\":\"" + String(CNAME[claudeNow()]) + "\",\"sess\":[";
  bool first = true;
  for (auto& c : cs) if (c.id[0]) { j += String(first ? "" : ",") + "[\"" + c.id + "\",\"" + CNAME[c.st] + "\"," + ((millis() - c.at) / 1000) + "," + (int)c.acked + "]"; first = false; }
  return j + "]}";
}

void onWs(AsyncWebSocket*, AsyncWebSocketClient* c, AwsEventType type, void* arg, uint8_t* data, size_t len) {
  if (type == WS_EVT_CONNECT) { c->text(stateJson()); return; }
  if (type != WS_EVT_DATA) return;
  AwsFrameInfo* info = (AwsFrameInfo*)arg;
  if (!(info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT)) return;
  String m((const char*)data, len);
  if (m == "led:1") ledManual = true; else if (m == "led:0") ledManual = false;
  else if (m == "reset") { presses = 0; touches = 0; }
  dirty = true;
}

void setup() {
  Serial.begin(115200);
  pinMode(LED, OUTPUT); memset(cs, 0, sizeof cs); pinMode(BTN, INPUT_PULLUP);
  WiFi.mode(WIFI_STA); WiFi.setHostname("esp32"); WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting");
  while (WiFi.status() != WL_CONNECTED) { digitalWrite(LED, !digitalRead(LED)); delay(250); Serial.print("."); }
  digitalWrite(LED, LOW);
  Serial.println("\nConnected. IP: " + WiFi.localIP().toString());
  // wireless updates: pio run -e ota -t upload (password in secrets.h / ota.ini). Also announces esp32.local.
  ArduinoOTA.setHostname("esp32"); ArduinoOTA.setPassword(OTA_PASS);
  ArduinoOTA.onStart([] { Serial.println("OTA update starting"); ws.textAll("{\"ota\":1}"); ws.closeAll(); });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) { digitalWrite(LED, (done / 8192) % 2); });
  ArduinoOTA.onEnd([] { Serial.println("OTA done, restarting"); });
  ArduinoOTA.onError([](ota_error_t e) { Serial.printf("OTA error %u\n", e); });
  ArduinoOTA.begin();
  MDNS.addService("http", "tcp", 80);
  for (int i = 0; i < NT; i++) { long sum = 0; for (int k = 0; k < 10; k++) { sum += touchRead(TP[i]); delay(5); } tBase[i] = sum / 10.0; tVal[i] = tBase[i]; tOn[i] = false; for (int k = 0; k < 5; k++) tHist[i][k] = tBase[i]; tLow[i] = 0; tSince[i] = 0; tAvg[i] = tBase[i];
    Serial.printf("Touch GPIO%d rests at %d\n", TP[i], (int)tBase[i]); }   // calibrated with Wi-Fi on (the radio shifts readings)
  ws.onEvent(onWs); server.addHandler(&ws);
  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) { r->send(200, "text/html; charset=utf-8", PAGE); });
  server.on("/claude", HTTP_GET, [](AsyncWebServerRequest* r) {
    String id = r->hasParam("s") ? r->getParam("s")->value() : "x", st = r->hasParam("st") ? r->getParam("st")->value() : "";
    id = id.substring(0, 11);
    CSess* slot = nullptr; CSess* oldest = &cs[0];
    for (auto& c : cs) { if (c.id[0] && id == c.id) slot = &c; if (!c.id[0] || (oldest->id[0] && c.at < oldest->at)) oldest = &c; }
    if (st == "end") { if (slot) slot->id[0] = 0; }
    else { CState n = st == "working" ? C_WORKING : st == "waiting" ? C_WAITING : st == "done" ? C_DONE : C_NONE;
      if (n == C_NONE) { r->send(400, "text/plain", "st must be working|waiting|done|end"); return; }
      if (!slot) { slot = oldest; strncpy(slot->id, id.c_str(), sizeof slot->id - 1); slot->id[sizeof slot->id - 1] = 0; }
      if (slot->st != n) slot->acked = false;
      slot->st = n; slot->at = millis(); }
    dirty = true; Serial.printf("Claude %s: %s\n", id.c_str(), st.c_str());
    r->send(200, "text/plain", CNAME[claudeNow()]); });
  server.on("/state", HTTP_GET, [](AsyncWebServerRequest* r) { r->send(200, "application/json", stateJson()); });
  server.begin();
}

void loop() {
  ArduinoOTA.handle();
  static unsigned long lastRead = 0, lastPush = 0, lastWifi = 0;
  if (millis() - lastRead >= 20) { lastRead = millis();
    bool b = digitalRead(BTN) == LOW;
    if (b != btnDown) { if (b) { presses++; flashUntil = millis() + 150; claudeAck(); Serial.printf("Button pressed (%d)\n", presses); } dirty = true; }
    btnDown = b;
    bool any = false;
    for (int i = 0; i < NT; i++) {
      tHist[i][tHi] = touchRead(TP[i]); int v = med5(tHist[i]); tVal[i] = v;
      bool low = tOn[i] ? v < tBase[i] * 0.93 : v < tBase[i] * 0.88;       // a touch lowers the reading; hysteresis avoids flicker
      tLow[i] = low ? tLow[i] + 1 : 0;
      bool on = tOn[i] ? low : tLow[i] >= 3;                                // must last 3 reads (60 ms): one-off spikes don't count
      if (!low) tBase[i] += (v - tBase[i]) * 0.02;                          // keep learning the resting level
      if (on && !tOn[i]) { touches++; lastPin = TP[i]; tSince[i] = millis(); tAvg[i] = v; claudeAck();
        Serial.printf("Touched GPIO%d: %d (rests %d)\n", TP[i], v, (int)tBase[i]); dirty = true; }
      if (on) { tAvg[i] += (v - tAvg[i]) * 0.05;
        // "touched" for 10 s at a steady level = something got plugged in (a wire): that is the new resting level
        if (millis() - tSince[i] > 10000 && abs(v - tAvg[i]) < tBase[i] * 0.03) { tBase[i] = tAvg[i]; on = false; tLow[i] = 0;
          Serial.printf("GPIO%d re-calibrated to %d\n", TP[i], (int)tBase[i]); }
        if (abs(v - tAvg[i]) >= tBase[i] * 0.03) tSince[i] = millis(); }
      if (on != tOn[i]) dirty = true;
      tOn[i] = on; any |= on;
    }
    touched = any; tHi = (tHi + 1) % 5;
    if (millis() - lastPush > 150) dirty = true;   // live readings
    int lvl = 0; unsigned long ms = millis();
    switch (claudeNow()) {
      case C_WORKING: { float ph = (ms % 2400) / 2400.0f; lvl = 8 + (int)(120 * (0.5f - 0.5f * cosf(ph * 6.2832f))); break; }   // slow glow
      case C_WAITING: { int t = ms % 1000; lvl = (t < 100 || (t >= 200 && t < 300)) ? 255 : 0; break; }                        // fast double blink
      case C_DONE: lvl = 255; break;                                                                                         // solid until acknowledged
      default: break; }
    if (touched || ms < flashUntil) lvl = lvl ? 0 : 255;   // a touch or press shows as an inverse flash
    if (ledManual) lvl = 255;
    analogWrite(LED, lvl);
  }
  if ((dirty || millis() - lastPush > 1000) && ws.count()) { ws.textAll(stateJson()); dirty = false; lastPush = millis(); }
  if (millis() - lastWifi > 2000) { lastWifi = millis(); ws.cleanupClients(); if (WiFi.status() != WL_CONNECTED) WiFi.reconnect(); }
}
