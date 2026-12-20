// SmartOJT - ESP32 TRUNG TAM tu PHAT WI-FI (lam router cho cac kiosk)
//   - Phat Wi-Fi "SmartOJT-NET" (WPA2), IP cua trung tam: 192.168.4.1, cap IP cho kiosk (DHCP)
//   - Giu gio (RTC DS1307) va BI MAT cua tung kiosk; moi 30 giay tinh ma QR moi cho TUNG kiosk
//   - Kiosk hoi ma qua HTTP:  GET http://192.168.4.1/qr?id=KIOSK-02  ->  "<payload QR>\n<epoch>"
//     moi lan hoi cung la "heartbeat" -> trung tam dem kiosk online
//   - Xem tinh trang:          GET http://192.168.4.1/status
//   - Chinh no cung la KIOSK-01: tu hien QR cua minh
//   - Go "OFF" / "ON" vao Serial: mo phong mat nguon / cap nguon lai (chi de test)

#include <WiFi.h>
#include <WebServer.h>
#include <WiFiUdp.h>
#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <RTClib.h>
#include "qrcode.h"
#include "mbedtls/md.h"

#define TFT_SCK  14
#define TFT_MOSI 13
#define TFT_CS   15
#define TFT_DC   27
#define TFT_RST  33
#define TFT_BL   32
#define RTC_SDA  21
#define RTC_SCL  22

const char* AP_SSID = "SmartOJT-NET";
const char* AP_PASS = "ojt-demo-2026";      // toi thieu 8 ky tu (WPA2)
const int   AP_CHANNEL = 1;
const int   AP_MAX_CLIENTS = 8;             // ESP32 cho toi da 10 thiet bi

const char* SELF_ID    = "KIOSK-01";
const uint32_t STEP_S  = 30;
const long TZ_OFFSET_S = 0;                 // RTC dang giu gio dia phuong
const uint32_t ONLINE_TIMEOUT_MS = 8000;

struct KioskInfo { const char* id; const char* secret; uint32_t lastSeenMs; };
KioskInfo kiosks[] = {
  { "KIOSK-01", "secret-kiosk-01", 0 },
  { "KIOSK-02", "secret-kiosk-02", 0 },
  { "KIOSK-03", "secret-kiosk-03", 0 },
  { "KIOSK-04", "secret-kiosk-04", 0 },
};
const int KIOSK_COUNT = sizeof(kiosks) / sizeof(kiosks[0]);

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);
RTC_DS1307 rtc;
WebServer server(80);
WiFiUDP udp;                                 // kiosk hoi ma qua UDP cong 4210: "Q KIOSK-02"
const uint16_t UDP_PORT = 4210;

bool rtcOk = false, apOk = false, powered = true;
uint32_t lastStep = 0, lastSecond = 0;
int lastStations = -1;
String serialLine;

// ---- HMAC-SHA256 (RFC 2104) ----
static void sha256_2(const uint8_t* a, size_t al, const uint8_t* b, size_t bl, uint8_t out[32]) {
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0);
  mbedtls_md_starts(&ctx);
  mbedtls_md_update(&ctx, a, al);
  mbedtls_md_update(&ctx, b, bl);
  mbedtls_md_finish(&ctx, out);
  mbedtls_md_free(&ctx);
}

String hmacHex(const char* secret, const String& msg) {
  uint8_t key[64] = {0}, ipad[64], opad[64], inner[32], out[32];
  size_t kl = strlen(secret);
  if (kl > 64) sha256_2((const uint8_t*)secret, kl, nullptr, 0, key); else memcpy(key, secret, kl);
  for (int i = 0; i < 64; i++) { ipad[i] = key[i] ^ 0x36; opad[i] = key[i] ^ 0x5c; }
  sha256_2(ipad, 64, (const uint8_t*)msg.c_str(), msg.length(), inner);
  sha256_2(opad, 64, inner, 32, out);
  char hex[17];
  for (int i = 0; i < 8; i++) sprintf(hex + i * 2, "%02x", out[i]);
  return String(hex);
}

String qrPayload(const KioskInfo& k, uint32_t step) {
  String base = String("OJT|") + k.id + "|" + step;
  return base + "|" + hmacHex(k.secret, base);
}

uint32_t nowEpoch() { return rtcOk ? rtc.now().unixtime() : 0; }

int onlineCount() {
  int n = 0;
  for (int i = 1; i < KIOSK_COUNT; i++)
    if (kiosks[i].lastSeenMs && millis() - kiosks[i].lastSeenMs < ONLINE_TIMEOUT_MS) n++;
  return n;
}

// ---- HTTP ----
void handleQr() {
  String id = server.arg("id");
  uint32_t epoch = nowEpoch();
  for (int i = 1; i < KIOSK_COUNT; i++) {
    if (id == kiosks[i].id) {
      if (!kiosks[i].lastSeenMs || millis() - kiosks[i].lastSeenMs > ONLINE_TIMEOUT_MS)
        Serial.printf("[GW] Kiosk online: %s (IP %s)\n", kiosks[i].id, server.client().remoteIP().toString().c_str());
      kiosks[i].lastSeenMs = millis();
      if (!epoch) { server.send(503, "text/plain", "chua co gio"); return; }
      server.send(200, "text/plain", qrPayload(kiosks[i], epoch / STEP_S) + "\n" + String(epoch));
      return;
    }
  }
  server.send(404, "text/plain", "kiosk khong co trong danh sach");
}

void handleStatus() {
  String s = "SmartOJT gateway\nwifi: " + String(AP_SSID) + "\nthiet bi da vao: " +
             String(WiFi.softAPgetStationNum()) + "\nkiosk online: " + String(onlineCount()) + "\n";
  for (int i = 1; i < KIOSK_COUNT; i++) {
    bool on = kiosks[i].lastSeenMs && millis() - kiosks[i].lastSeenMs < ONLINE_TIMEOUT_MS;
    s += String(kiosks[i].id) + ": " + (on ? "online" : "offline") + "\n";
  }
  server.send(200, "text/plain", s);
}

// Kiosk gui "Q <KIOSK_ID>" -> tra "<payload QR>\n<epoch>" (cung la heartbeat)
void handleUdp() {
  int len = udp.parsePacket();
  if (len <= 0) return;
  char buf[32] = {0};
  udp.read(buf, sizeof(buf) - 1);
  if (strncmp(buf, "Q ", 2) != 0) return;
  String id(buf + 2);
  id.trim();
  uint32_t epoch = nowEpoch();
  for (int i = 1; i < KIOSK_COUNT; i++) {
    if (id == kiosks[i].id) {
      if (!kiosks[i].lastSeenMs || millis() - kiosks[i].lastSeenMs > ONLINE_TIMEOUT_MS)
        Serial.printf("[GW] Kiosk online: %s (IP %s)\n", kiosks[i].id, udp.remoteIP().toString().c_str());
      kiosks[i].lastSeenMs = millis();
      if (!epoch) return;
      String msg = qrPayload(kiosks[i], epoch / STEP_S) + "\n" + String(epoch);
      IPAddress kip = udp.remoteIP();
      udp.beginPacket(kip, 4211);                         // tra loi thang cho kiosk
      udp.print(msg);
      udp.endPacket();
      udp.beginPacket(IPAddress(192, 168, 4, 255), 4211); // va phat cho ca mang (kiosk tu loc ID)
      udp.print(msg);
      udp.endPacket();
      return;
    }
  }
}

void startAP() {
  WiFi.mode(WIFI_AP);
  apOk = WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL, 0, AP_MAX_CLIENTS);
  server.begin();
  udp.begin(UDP_PORT);
  Serial.printf("[GW] Phat Wi-Fi %s: %s, IP %s\n", AP_SSID, apOk ? "OK" : "LOI",
                WiFi.softAPIP().toString().c_str());
}

// ---- Man hinh ----
void drawQRModules(esp_qrcode_handle_t qr) {
  const int n = esp_qrcode_get_size(qr), scale = 6, size = n * scale;
  const int x0 = (240 - size) / 2, y0 = 50;
  tft.fillRect(0, 34, 240, 234, ILI9341_BLACK);
  tft.fillRect(x0 - 12, y0 - 12, size + 24, size + 24, ILI9341_WHITE);
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (esp_qrcode_get_module(qr, x, y))
        tft.fillRect(x0 + x * scale, y0 + y * scale, scale, scale, ILI9341_BLACK);
}

void drawQR(const String& text) {
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = drawQRModules;
  cfg.max_qrcode_version = 4;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
  esp_qrcode_generate(&cfg, text.c_str());
}

void drawHeader() {
  tft.fillScreen(ILI9341_BLACK);
  tft.fillRect(0, 0, 240, 34, ILI9341_DARKGREEN);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 9);
  tft.print("GATEWAY KIOSK-01");
}

void drawStatus(uint32_t epoch) {
  tft.fillRect(0, 268, 240, 52, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(8, 272);
  uint32_t l = epoch + TZ_OFFSET_S;
  char buf[24];
  sprintf(buf, "%02lu:%02lu:%02lu  %lus", (unsigned long)(l / 3600) % 24, (unsigned long)(l / 60) % 60,
          (unsigned long)l % 60, (unsigned long)(STEP_S - epoch % STEP_S));
  tft.print(buf);
  tft.setTextSize(1);
  tft.setCursor(8, 296);
  tft.setTextColor(apOk ? ILI9341_GREEN : ILI9341_RED);
  tft.print(apOk ? "Phat Wi-Fi: " : "LOI phat Wi-Fi ");
  tft.print(AP_SSID);
  tft.setCursor(8, 308);
  tft.setTextColor(ILI9341_YELLOW);
  tft.print("Thiet bi vao: ");
  tft.print(WiFi.softAPgetStationNum());
  tft.print("   Kiosk online: ");
  tft.print(onlineCount());
}

// ---- Mo phong mat nguon (test) ----
void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\r' && c != '\n') { serialLine += c; continue; }
    serialLine.trim();
    serialLine.toUpperCase();
    if (serialLine == "OFF" && powered) {
      powered = false;
      server.stop();
      udp.stop();
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_OFF);
      digitalWrite(TFT_BL, LOW);
      tft.fillScreen(ILI9341_BLACK);
      Serial.println("[GW] TAT GATEWAY (mo phong mat nguon) - ngung phat Wi-Fi");
    } else if (serialLine == "ON" && !powered) {
      powered = true;
      for (int i = 0; i < KIOSK_COUNT; i++) kiosks[i].lastSeenMs = 0;
      digitalWrite(TFT_BL, HIGH);
      drawHeader();
      lastStep = 0;
      lastStations = -1;
      Serial.println("[GW] BAT GATEWAY - phat Wi-Fi lai");
      startAP();
    }
    serialLine = "";
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  hspi.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  tft.begin();
  drawHeader();

  Wire.begin(RTC_SDA, RTC_SCL);
  rtcOk = rtc.begin();
  Serial.printf("[GW] RTC: %s\n", rtcOk ? "OK" : "khong tim thay");

  server.on("/qr", handleQr);
  server.on("/status", handleStatus);
  startAP();
}

void loop() {
  handleSerial();
  if (!powered) { delay(20); return; }
  server.handleClient();
  handleUdp();

  int st = WiFi.softAPgetStationNum();
  if (st != lastStations) {
    lastStations = st;
    Serial.printf("[GW] So thiet bi dang vao Wi-Fi %s: %d\n", AP_SSID, st);
  }

  uint32_t epoch = nowEpoch();
  if (epoch) {
    uint32_t step = epoch / STEP_S;
    if (step != lastStep) {
      lastStep = step;
      String p = qrPayload(kiosks[0], step);
      drawQR(p);
      Serial.println("[GW] QR KIOSK-01: " + p);
      for (int i = 1; i < KIOSK_COUNT; i++)
        Serial.println("[GW] gui " + String(kiosks[i].id) + ": " + qrPayload(kiosks[i], step));
    }
  }
  if (epoch != lastSecond) {
    lastSecond = epoch;
    drawStatus(epoch);
  }
  delay(2);
}
