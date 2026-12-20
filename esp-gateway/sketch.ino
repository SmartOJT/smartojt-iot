// SmartOJT - ESP32 TRUNG TAM (Gateway)
// Vai tro "router" tam thoi khi chua co LAN:
//   - Phat Wi-Fi rieng "SmartOJT-NET" (SoftAP, IP 192.168.4.1) cho cac ESP32 kiosk bat vao
//   - (Tuy chon) Dong thoi bat Wi-Fi co Internet de lay gio NTP
//   - Giu gio (NTP/RTC) va BI MAT cua tung kiosk -> tinh ma QR cho tung kiosk
//   - Kiosk hoi: GET http://192.168.4.1/qr?id=KIOSK-02  -> tra ve ma QR dung cua kiosk do
//   - Chinh no cung la mot kiosk (KIOSK-01), hien QR + so kiosk dang online tren man hinh
//
// Phan cung: ESP32 + man ILI9341 (HSPI) + RTC (I2C) - giong so do kiosk.

#include <WiFi.h>
#include <WebServer.h>
#include <SPI.h>
#include <Wire.h>
#include <time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <RTClib.h>
#include "qrcode.h"      // bo tao QR co san cua ESP32 (khong cai thu vien "QRCode")
#include "mbedtls/md.h"

// ---- Chan ket noi ----
#define TFT_SCK  14
#define TFT_MOSI 13
#define TFT_CS   15
#define TFT_DC   27
#define TFT_RST  33
#define TFT_BL   32
#define RTC_SDA  21
#define RTC_SCL  22

// ---- Mang noi bo do ESP32 nay phat ra ----
const char* AP_SSID = "SmartOJT-NET";
const char* AP_PASS = "ojt-demo-2026";   // toi thieu 8 ky tu (WPA2)
const int   AP_CHANNEL = 6;
const int   AP_MAX_CLIENTS = 8;           // ESP32 cho toi da 10

// ---- (Tuy chon) Wi-Fi co Internet de lay gio NTP. De "" neu khong co ----
const char* UPLINK_SSID = "Wokwi-GUEST";  // phan cung that: Wi-Fi cong ty / dien thoai
const char* UPLINK_PASS = "";

// ---- Cau hinh QR ----
const char* SELF_ID    = "KIOSK-01";
const uint32_t STEP_S  = 30;
const long TZ_OFFSET_S = 7 * 3600;

// Bi mat cua tung kiosk. Chi gateway giu, kiosk KHONG biet -> lay may kiosk ra cung khong gia QR duoc.
// That: backend cap khi admin dang ky kiosk.
struct KioskInfo { const char* id; const char* secret; uint32_t lastSeenMs; };
KioskInfo kiosks[] = {
  { "KIOSK-01", "secret-kiosk-01", 0 },
  { "KIOSK-02", "secret-kiosk-02", 0 },
  { "KIOSK-03", "secret-kiosk-03", 0 },
  { "KIOSK-04", "secret-kiosk-04", 0 },
};
const int KIOSK_COUNT = sizeof(kiosks) / sizeof(kiosks[0]);
const uint32_t ONLINE_TIMEOUT_MS = 5000;   // khong hoi trong 5s -> coi nhu offline

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);
RTC_DS1307 rtc;
WebServer server(80);

bool rtcOk = false;
bool apOk = false;
bool rtcSynced = false;
uint32_t lastStep = 0;
uint32_t lastSecond = 0;

KioskInfo* findKiosk(const String& id) {
  for (int i = 0; i < KIOSK_COUNT; i++)
    if (id == kiosks[i].id) return &kiosks[i];
  return nullptr;
}

String hmacHex(const char* secret, const String& msg) {
  uint8_t out[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&ctx, (const unsigned char*)secret, strlen(secret));
  mbedtls_md_hmac_update(&ctx, (const unsigned char*)msg.c_str(), msg.length());
  mbedtls_md_hmac_finish(&ctx, out);
  mbedtls_md_free(&ctx);
  char hex[17];
  for (int i = 0; i < 8; i++) sprintf(hex + i * 2, "%02x", out[i]);
  return String(hex);
}

uint32_t nowEpoch() {
  time_t t = time(nullptr);
  if (t > 1700000000) return (uint32_t)t;
  if (rtcOk) return rtc.now().unixtime();
  return 0;
}

// Ma QR cua mot kiosk tai mot buoc thoi gian: OJT|<id>|<step>|<hmac>
String qrPayload(const KioskInfo& k, uint32_t step) {
  String base = String("OJT|") + k.id + "|" + step;
  return base + "|" + hmacHex(k.secret, base);
}

int onlineCount() {
  int n = 0;
  uint32_t now = millis();
  for (int i = 0; i < KIOSK_COUNT; i++) {
    if (String(kiosks[i].id) == SELF_ID) continue;
    if (kiosks[i].lastSeenMs && now - kiosks[i].lastSeenMs < ONLINE_TIMEOUT_MS) n++;
  }
  return n;
}

// ---- HTTP cho kiosk ----
// GET /qr?id=KIOSK-02  ->  3 dong text: payload / so giay con lai / epoch
void handleQr() {
  String id = server.arg("id");
  KioskInfo* k = findKiosk(id);
  if (!k) { server.send(404, "text/plain", "unknown kiosk\n"); return; }
  uint32_t epoch = nowEpoch();
  if (epoch == 0) { server.send(503, "text/plain", "no time\n"); return; }
  k->lastSeenMs = millis();
  String body = qrPayload(*k, epoch / STEP_S) + "\n" +
                String(STEP_S - epoch % STEP_S) + "\n" + String(epoch) + "\n";
  server.send(200, "text/plain", body);
}

// GET /status -> xem nhanh trang thai (mo bang dien thoai/laptop bat vao SmartOJT-NET)
void handleStatus() {
  String s = "SmartOJT gateway\n";
  s += "time: " + String(nowEpoch()) + "\n";
  s += "stations: " + String(WiFi.softAPgetStationNum()) + "\n";
  uint32_t now = millis();
  for (int i = 0; i < KIOSK_COUNT; i++) {
    bool on = String(kiosks[i].id) == SELF_ID ||
              (kiosks[i].lastSeenMs && now - kiosks[i].lastSeenMs < ONLINE_TIMEOUT_MS);
    s += String(kiosks[i].id) + ": " + (on ? "online" : "offline") + "\n";
  }
  server.send(200, "text/plain", s);
}

// ---- Man hinh ----
void drawQRModules(esp_qrcode_handle_t qr) {
  const int n = esp_qrcode_get_size(qr);
  const int scale = 6;
  const int size = n * scale;
  const int x0 = (240 - size) / 2;
  const int y0 = 50;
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
  tft.fillRect(0, 0, 240, 34, ILI9341_DARKGREEN);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 9);
  tft.print("GATEWAY ");
  tft.print(SELF_ID);
}

void drawStatus(uint32_t epoch) {
  tft.fillRect(0, 268, 240, 52, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(8, 272);
  if (epoch == 0) {
    tft.print("Chua co gio!");
  } else {
    uint32_t local = epoch + TZ_OFFSET_S;
    char buf[16];
    sprintf(buf, "%02lu:%02lu:%02lu", (unsigned long)(local / 3600) % 24,
            (unsigned long)(local / 60) % 60, (unsigned long)local % 60);
    tft.print(buf);
    tft.print("  ");
    tft.print(STEP_S - epoch % STEP_S);
    tft.print("s ");
  }
  tft.setTextSize(1);
  tft.setCursor(8, 296);
  tft.setTextColor(apOk ? ILI9341_GREEN : ILI9341_RED);
  tft.print(apOk ? "AP SmartOJT-NET OK" : "AP LOI");
  tft.setTextColor(ILI9341_YELLOW);
  tft.print("  Kiosk online: ");
  tft.print(onlineCount());
  tft.setCursor(8, 308);
  bool uplink = WiFi.status() == WL_CONNECTED;
  tft.setTextColor(uplink ? ILI9341_GREEN : ILI9341_LIGHTGREY);
  tft.print(uplink ? "Internet OK (NTP)" : "Khong Internet (dung RTC)");
}

void setup() {
  Serial.begin(115200);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  hspi.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  tft.begin();
  tft.setRotation(0);
  tft.fillScreen(ILI9341_BLACK);
  drawHeader();
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 120);
  tft.print("Dang khoi dong...");

  Wire.begin(RTC_SDA, RTC_SCL);
  rtcOk = rtc.begin();
  Serial.printf("RTC: %s\n", rtcOk ? "OK" : "khong tim thay");

  // AP (cho kiosk) + STA (len Internet) chay cung luc
  WiFi.mode(WIFI_AP_STA);
  apOk = WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL, 0, AP_MAX_CLIENTS);
  Serial.printf("AP %s: %s, IP %s\n", AP_SSID, apOk ? "OK" : "LOI",
                WiFi.softAPIP().toString().c_str());

  if (strlen(UPLINK_SSID) > 0) {
    // Khong ep kenh: ESP32 chi co 1 radio, khi bat duoc Wi-Fi Internet thi AP tu chuyen
    // sang dung kenh cua Wi-Fi do. Kiosk tu quet tat ca kenh nen van tim thay.
    WiFi.begin(UPLINK_SSID, UPLINK_PASS);
    configTime(0, 0, "pool.ntp.org", "time.google.com");
  }

  server.on("/qr", handleQr);
  server.on("/status", handleStatus);
  server.begin();
  Serial.println("HTTP server: http://192.168.4.1/qr?id=KIOSK-02");

  tft.fillRect(0, 34, 240, 234, ILI9341_BLACK);
}

void loop() {
  server.handleClient();

  if (!rtcSynced && rtcOk && time(nullptr) > 1700000000) {
    rtc.adjust(DateTime((uint32_t)time(nullptr)));
    rtcSynced = true;
    Serial.println("Da dong bo RTC theo NTP");
  }

  uint32_t epoch = nowEpoch();
  if (epoch != 0) {
    uint32_t step = epoch / STEP_S;
    if (step != lastStep) {
      lastStep = step;
      String payload = qrPayload(*findKiosk(SELF_ID), step);
      drawQR(payload);
      Serial.println("QR " + String(SELF_ID) + ": " + payload);
    }
  }
  if (epoch != lastSecond) {
    lastSecond = epoch;
    drawStatus(epoch);
  }
  delay(5);
}
