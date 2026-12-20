// SmartOJT - ESP32 KIOSK (Node)
// Bat vao Wi-Fi "SmartOJT-NET" do ESP32 trung tam (gateway) phat ra,
// moi giay hoi gateway ma QR cua minh roi hien len man hinh.
// Kiosk KHONG giu bi mat va KHONG tu tinh QR: mat ket noi gateway thi an QR (an toan).
//
// Moi kiosk chi can doi KIOSK_ID truoc khi nap code.
// Phan cung: ESP32 + man ILI9341 (HSPI). RTC khong can.

#include <WiFi.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include "qrcode.h"      // bo tao QR co san cua ESP32 (khong cai thu vien "QRCode")

// ---- Chan ket noi ----
#define TFT_SCK  14
#define TFT_MOSI 13
#define TFT_CS   15
#define TFT_DC   27
#define TFT_RST  33
#define TFT_BL   32

// ---- Cau hinh kiosk ----
const char* KIOSK_ID = "KIOSK-02";             // KIOSK-02, KIOSK-03, ... moi con mot ma
const char* AP_SSID  = "SmartOJT-NET";         // mang cua gateway
const char* AP_PASS  = "ojt-demo-2026";
const char* GATEWAY_URL = "http://192.168.4.1/qr?id=";
const uint32_t POLL_MS = 1000;                 // hoi gateway moi giay
const uint32_t STEP_S  = 30;
const long TZ_OFFSET_S = 7 * 3600;

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);

String currentPayload = "";
uint32_t serverEpoch = 0;        // gio gateway gui lan cuoi
uint32_t serverEpochAtMs = 0;    // millis() luc nhan duoc gio do
uint32_t lastOkMs = 0;           // lan cuoi hoi gateway thanh cong
uint32_t lastPollMs = 0;
uint32_t lastDrawSecond = 0;
bool qrShown = false;
String lastError = "";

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
  tft.fillRect(0, 0, 240, 34, ILI9341_NAVY);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 9);
  tft.print("SmartOJT ");
  tft.print(KIOSK_ID);
}

void drawMessage(const char* line1, const char* line2) {
  tft.fillRect(0, 34, 240, 234, ILI9341_BLACK);
  tft.setTextColor(ILI9341_ORANGE);
  tft.setTextSize(2);
  tft.setCursor(8, 120);
  tft.print(line1);
  tft.setTextSize(1);
  tft.setTextColor(ILI9341_LIGHTGREY);
  tft.setCursor(8, 150);
  tft.print(line2);
}

uint32_t nowEpoch() {
  if (serverEpoch == 0) return 0;
  return serverEpoch + (millis() - serverEpochAtMs) / 1000;
}

void drawStatus() {
  tft.fillRect(0, 268, 240, 52, ILI9341_BLACK);
  uint32_t epoch = nowEpoch();
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(8, 272);
  if (epoch && qrShown) {
    uint32_t local = epoch + TZ_OFFSET_S;
    char buf[16];
    sprintf(buf, "%02lu:%02lu:%02lu", (unsigned long)(local / 3600) % 24,
            (unsigned long)(local / 60) % 60, (unsigned long)local % 60);
    tft.print(buf);
    tft.print("  ");
    tft.print(STEP_S - epoch % STEP_S);
    tft.print("s ");
  } else {
    tft.print("--:--:--");
  }
  tft.setTextSize(1);
  tft.setCursor(8, 296);
  bool wifi = WiFi.status() == WL_CONNECTED;
  tft.setTextColor(wifi ? ILI9341_GREEN : ILI9341_RED);
  tft.print(wifi ? "Wi-Fi SmartOJT-NET OK" : "Chua bat duoc SmartOJT-NET");
  tft.setCursor(8, 308);
  bool gw = lastOkMs && millis() - lastOkMs < 3000;
  tft.setTextColor(gw ? ILI9341_GREEN : ILI9341_RED);
  if (gw) tft.print("Gateway OK");
  else { tft.print("Gateway: "); tft.print(lastError); }
}

// ---- Hoi gateway ----
void pollGateway() {
  if (WiFi.status() != WL_CONNECTED) { lastError = "chua co Wi-Fi"; return; }
  HTTPClient http;
  http.setTimeout(800);
  http.begin(String(GATEWAY_URL) + KIOSK_ID);
  int code = http.GET();
  if (code == 200) {
    String body = http.getString();               // payload \n remain \n epoch
    int a = body.indexOf('\n');
    int b = body.indexOf('\n', a + 1);
    String payload = body.substring(0, a);
    serverEpoch = body.substring(b + 1).toInt();
    serverEpochAtMs = millis();
    lastOkMs = millis();
    lastError = "";
    if (payload != currentPayload || !qrShown) {
      currentPayload = payload;
      drawQR(payload);
      qrShown = true;
      Serial.println("QR moi tu gateway: " + payload);
    }
  } else {
    lastError = code > 0 ? ("HTTP " + String(code)) : "khong ket noi duoc";
  }
  http.end();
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
  drawMessage("Dang tim gateway", AP_SSID);

  WiFi.mode(WIFI_STA);
  // Khong ep kenh: gateway co the doi kenh theo Wi-Fi Internet cua no -> de kiosk tu quet
  WiFi.begin(AP_SSID, AP_PASS);
  WiFi.setAutoReconnect(true);   // gateway khoi dong lai -> kiosk tu vao lai
  Serial.printf("%s: dang bat Wi-Fi %s\n", KIOSK_ID, AP_SSID);
}

void loop() {
  static bool wasConnected = false;
  bool connected = WiFi.status() == WL_CONNECTED;
  if (connected != wasConnected) {
    wasConnected = connected;
    if (connected) Serial.printf("Da vao %s, IP %s\n", AP_SSID, WiFi.localIP().toString().c_str());
    else           Serial.println("Mat Wi-Fi gateway");
  }

  if (millis() - lastPollMs >= POLL_MS) {
    lastPollMs = millis();
    pollGateway();
  }

  // Mat gateway lau hon 1 chu ky QR -> an QR, khong hien ma cu da het han
  if (qrShown && millis() - lastOkMs > STEP_S * 1000UL) {
    qrShown = false;
    currentPayload = "";
    drawMessage("MAT KET NOI", "Kiem tra gateway / Wi-Fi SmartOJT-NET");
    Serial.println("Mat gateway qua lau -> an QR");
  }

  uint32_t sec = millis() / 1000;
  if (sec != lastDrawSecond) {
    lastDrawSecond = sec;
    drawStatus();
  }
  delay(10);
}
