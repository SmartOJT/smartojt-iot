// SmartOJT - ESP32 KIOSK: vao Wi-Fi do ESP32 TRUNG TAM phat, hoi ma QR cua minh moi 2 giay
//   UDP: gui "Q <KIOSK_ID>" toi 192.168.4.1:4210 -> nhan "<payload QR>\n<epoch cua trung tam>"
// Kiosk KHONG giu bi mat, KHONG tu tinh QR, tinh gio theo gio trung tam gui kem.
// Ma het han ma chua co ma moi -> an QR. Build voi -DKIOSK_ID_STR="\"KIOSK-03\"" de doi ID.

#include <WiFi.h>
#include <WiFiUdp.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include "qrcode.h"

#define TFT_SCK  14
#define TFT_MOSI 13
#define TFT_CS   15
#define TFT_DC   27
#define TFT_RST  33
#define TFT_BL   32

#ifndef KIOSK_ID_STR
#define KIOSK_ID_STR "KIOSK-02"
#endif
const char* KIOSK_ID    = KIOSK_ID_STR;
const char* AP_SSID     = "SmartOJT-NET";      // Wi-Fi do trung tam phat
const char* AP_PASS     = "ojt-demo-2026";
const uint32_t POLL_MS  = 2000;
const uint32_t STEP_S   = 30;
const uint32_t GRACE_S  = 5;
const long TZ_OFFSET_S  = 0;

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);

String currentPayload = "";
uint32_t rxStep = 0, rxEpoch = 0, rxAtMs = 0, lastRxMs = 0, lastPollMs = 0, lastJoinMs = 0, lastDrawSec = 0;
bool qrShown = false, wasConnected = false;

uint32_t nowEpoch() { return rxEpoch ? rxEpoch + (millis() - rxAtMs) / 1000 : 0; }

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

void drawMessage(const char* l1, const char* l2) {
  tft.fillRect(0, 34, 240, 234, ILI9341_BLACK);
  tft.setTextColor(ILI9341_ORANGE);
  tft.setTextSize(2);
  tft.setCursor(8, 120);
  tft.print(l1);
  tft.setTextSize(1);
  tft.setTextColor(ILI9341_LIGHTGREY);
  tft.setCursor(8, 150);
  tft.print(l2);
}

void drawStatus() {
  tft.fillRect(0, 268, 240, 52, ILI9341_BLACK);
  uint32_t e = nowEpoch();
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(8, 272);
  if (e && qrShown) {
    uint32_t l = e + TZ_OFFSET_S;
    char buf[24];
    sprintf(buf, "%02lu:%02lu:%02lu  %lus", (unsigned long)(l / 3600) % 24, (unsigned long)(l / 60) % 60,
            (unsigned long)l % 60, (unsigned long)(STEP_S - e % STEP_S));
    tft.print(buf);
  } else {
    tft.print("--:--:--");
  }
  tft.setTextSize(1);
  tft.setCursor(8, 296);
  bool wifi = WiFi.status() == WL_CONNECTED;
  tft.setTextColor(wifi ? ILI9341_GREEN : ILI9341_RED);
  tft.print(wifi ? "Wi-Fi " : "Dang tim Wi-Fi ");
  tft.print(AP_SSID);
  if (wifi) { tft.print("  IP "); tft.print(WiFi.localIP()); }
  tft.setCursor(8, 308);
  bool fresh = lastRxMs && millis() - lastRxMs < 6000;
  tft.setTextColor(fresh ? ILI9341_GREEN : ILI9341_YELLOW);
  tft.print(fresh ? "Gateway OK" : "Cho gateway...");
}

// Nhan ma: "<payload QR>\n<epoch>"
void applyBody(const String& body) {
    int nl = body.indexOf('\n');
    uint32_t epoch = nl > 0 ? body.substring(nl + 1).toInt() : 0;
    if (epoch) {
      rxEpoch = epoch;
      rxAtMs = millis();
      lastRxMs = millis();
      rxStep = epoch / STEP_S;
      String qr = body.substring(0, nl);
      if (qr != currentPayload) {
        currentPayload = qr;
        drawQR(qr);
        qrShown = true;
        Serial.printf("[%s] QR moi tu gateway: %s\n", KIOSK_ID, qr.c_str());
      }
    }
}

// Hoi ma qua UDP (gui "Q <KIOSK_ID>" toi 192.168.4.1:4210), tra loi xu ly trong checkUdp()
WiFiUDP udp;
bool udpStarted = false;
void poll() {
  if (!udpStarted) { udp.begin(4211); udpStarted = true; }
  udp.beginPacket(IPAddress(192, 168, 4, 1), 4210);
  udp.print(String("Q ") + KIOSK_ID);
  udp.endPacket();
}

void checkUdp() {
  if (!udpStarted) return;
  int len = udp.parsePacket();
  if (len <= 0) return;
  char buf[96] = {0};
  udp.read(buf, sizeof(buf) - 1);
  String body(buf);
  if (body.indexOf(String("|") + KIOSK_ID + "|") < 0) return;   // ma cua kiosk khac -> bo qua
  static bool first = true;
  if (first) { first = false; Serial.printf("[%s] trung tam da tra loi qua UDP\n", KIOSK_ID); }
  applyBody(body);
}

void setup() {
  Serial.begin(115200);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  hspi.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  tft.begin();
  tft.fillScreen(ILI9341_BLACK);
  tft.fillRect(0, 0, 240, 34, ILI9341_NAVY);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 9);
  tft.print("SmartOJT ");
  tft.print(KIOSK_ID);
  drawMessage("Dang tim gateway", "Dang vao Wi-Fi SmartOJT-NET");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  // IP co dinh theo so kiosk: KIOSK-02 -> 192.168.4.12, KIOSK-03 -> 192.168.4.13 ...
  int num = atoi(KIOSK_ID + strlen(KIOSK_ID) - 2);
  WiFi.config(IPAddress(192, 168, 4, 10 + num), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  WiFi.begin(AP_SSID, AP_PASS);
  lastJoinMs = millis();
  Serial.printf("[%s] khoi dong, dang vao Wi-Fi %s\n", KIOSK_ID, AP_SSID);
}

void loop() {
  bool connected = WiFi.status() == WL_CONNECTED;
  if (connected != wasConnected) {
    wasConnected = connected;
    if (connected) Serial.printf("[%s] Da vao Wi-Fi %s, IP %s\n", KIOSK_ID, AP_SSID, WiFi.localIP().toString().c_str());
    else Serial.printf("[%s] Mat Wi-Fi %s\n", KIOSK_ID, AP_SSID);
  }
  static uint32_t lastDbgMs = 0;
  if (!connected && millis() - lastDbgMs > 5000) {
    lastDbgMs = millis();
    Serial.printf("[%s] trang thai Wi-Fi: %d (3=da vao, 6=mat ket noi, 1=khong thay mang)\n", KIOSK_ID, WiFi.status());
  }
  if (!connected && millis() - lastJoinMs > 30000) {         // mat Wi-Fi lau -> thu vao lai
    lastJoinMs = millis();
    WiFi.disconnect();
    WiFi.begin(AP_SSID, AP_PASS);
  }
  if (connected) checkUdp();
  if (connected && millis() - lastPollMs >= POLL_MS) {
    lastPollMs = millis();
    poll();
  }

  uint32_t e = nowEpoch();
  if (qrShown && e > (rxStep + 1) * STEP_S + GRACE_S) {
    qrShown = false;
    currentPayload = "";
    drawMessage("MAT KET NOI", "Ma QR het han, cho gateway gui ma moi");
    Serial.printf("[%s] Ma QR het han, khong co ma moi -> an QR\n", KIOSK_ID);
  }

  uint32_t s = millis() / 1000;
  if (s != lastDrawSec) { lastDrawSec = s; drawStatus(); }
  delay(10);
}
