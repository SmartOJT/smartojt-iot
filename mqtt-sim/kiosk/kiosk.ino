// SmartOJT - ESP32 KIOSK - ban Wi-Fi + MQTT
//   subscribe  <PREFIX>/qr/<KIOSK_ID>   noi dung: <payload QR>\n<epoch cua gateway>
//   publish    <PREFIX>/hb/<KIOSK_ID>   heartbeat moi 2 giay
// Kiosk KHONG giu bi mat, KHONG tu tinh QR, tinh gio theo gio gateway gui kem.
// Ma het han ma chua co ma moi -> an QR. Build voi -DKIOSK_ID_STR="\"KIOSK-03\"" de doi ID.

#include <WiFi.h>
#include <PubSubClient.h>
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
const char* KIOSK_ID  = KIOSK_ID_STR;
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const int   WIFI_CHANNEL = 6;
const char* MQTT_HOST = "broker.hivemq.com";   // phai giong gateway
const int   MQTT_PORT = 1883;
const char* PREFIX    = "smartojt-sim-q8v3";   // phai giong gateway
const uint32_t STEP_S  = 30;
const uint32_t GRACE_S = 5;
const long TZ_OFFSET_S = 7 * 3600;

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);
WiFiClient net;
PubSubClient mqtt(net);

String currentPayload = "", pendingPayload = "";
uint32_t rxStep = 0, rxEpoch = 0, rxAtMs = 0, lastRxMs = 0, lastHbMs = 0, lastMqttTryMs = 0, lastDrawSec = 0;
bool qrShown = false, pendingDraw = false;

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
  tft.print(wifi ? "Wi-Fi OK" : "Chua co Wi-Fi");
  tft.setCursor(8, 308);
  bool fresh = lastRxMs && millis() - lastRxMs < 6000;
  if (!mqtt.connected()) { tft.setTextColor(ILI9341_RED); tft.print("Chua ket noi MQTT"); }
  else if (fresh)        { tft.setTextColor(ILI9341_GREEN); tft.print("Gateway OK"); }
  else                   { tft.setTextColor(ILI9341_YELLOW); tft.print("MQTT OK, cho gateway"); }
}

void onMqtt(char* topic, byte* payload, unsigned int len) {
  String body;
  body.reserve(len);
  for (unsigned int i = 0; i < len; i++) body += (char)payload[i];
  int nl = body.indexOf('\n');
  if (nl < 0) return;
  uint32_t epoch = body.substring(nl + 1).toInt();
  if (!epoch) return;
  rxEpoch = epoch;
  rxAtMs = millis();
  lastRxMs = millis();
  rxStep = epoch / STEP_S;
  String qr = body.substring(0, nl);
  if (qr != currentPayload) { pendingPayload = qr; pendingDraw = true; }
}

void mqttEnsure() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  if (millis() - lastMqttTryMs < 3000) return;
  lastMqttTryMs = millis();
  String cid = String("ojt-") + KIOSK_ID + "-" + String(esp_random() & 0xffffff, HEX);
  if (mqtt.connect(cid.c_str())) {
    mqtt.subscribe((String(PREFIX) + "/qr/" + KIOSK_ID).c_str());
    Serial.printf("[%s] MQTT: da ket noi, cho ma QR tu gateway\n", KIOSK_ID);
  } else {
    Serial.printf("[%s] MQTT: loi ket noi (%d)\n", KIOSK_ID, mqtt.state());
  }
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
  drawMessage("Dang tim gateway", "Cho ma QR tu ESP32 trung tam");

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, WIFI_CHANNEL);
  WiFi.setAutoReconnect(true);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setBufferSize(512);
  Serial.printf("[%s] khoi dong\n", KIOSK_ID);
}

void loop() {
  mqttEnsure();
  mqtt.loop();

  if (pendingDraw) {
    pendingDraw = false;
    currentPayload = pendingPayload;
    drawQR(currentPayload);
    qrShown = true;
    Serial.printf("[%s] QR moi tu gateway: %s\n", KIOSK_ID, currentPayload.c_str());
  }

  if (mqtt.connected() && millis() - lastHbMs > 2000) {
    lastHbMs = millis();
    mqtt.publish((String(PREFIX) + "/hb/" + KIOSK_ID).c_str(), "1");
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
