// SmartOJT - ESP32 KIOSK (Node) - ban MQTT
// Nhan ma QR cua minh tu ESP32 trung tam qua MQTT va hien len man hinh:
//   subscribe  <PREFIX>/qr/<KIOSK_ID>    noi dung: <payload QR>\n<epoch>
//   publish    <PREFIX>/hb/<KIOSK_ID>    heartbeat moi 2 giay (de gateway dem online)
// Kiosk KHONG giu bi mat va KHONG tu tinh QR. Ma het han ma chua co ma moi -> an QR.
//
// Moi kiosk chi can doi KIOSK_ID truoc khi nap code.

#include <WiFi.h>
#include <PubSubClient.h>
#include <SPI.h>
#include <time.h>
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

// ---- Cau hinh ----
const char* KIOSK_ID  = "KIOSK-02";             // KIOSK-02, KIOSK-03, ...
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const int   WIFI_CHANNEL = 6;                  // Wokwi-GUEST o kenh 6; phan cung that: 0 (tu do)
const char* MQTT_HOST = "broker.hivemq.com";   // phai giong gateway
const int   MQTT_PORT = 1883;
const char* PREFIX    = "smartojt-demo-k7q2";  // phai giong gateway
const uint32_t STEP_S = 30;
const uint32_t GRACE_S = 5;                    // cho them 5s sau khi ma het han
const long TZ_OFFSET_S = 7 * 3600;

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);
WiFiClient net;
PubSubClient mqtt(net);

String currentPayload = "";
uint32_t rxStep = 0;           // buoc cua ma dang hien
uint32_t rxEpoch = 0;          // gio gateway gui kem
uint32_t rxAtMs = 0;           // millis() luc nhan
bool qrShown = false;
bool pendingDraw = false;      // ve trong loop(), khong ve trong callback MQTT
uint32_t lastHbMs = 0;
uint32_t lastMqttTryMs = 0;
uint32_t lastDrawSecond = 0;

uint32_t nowEpoch() {
  time_t t = time(nullptr);
  if (t > 1700000000) return (uint32_t)t;                 // co NTP
  if (rxEpoch) return rxEpoch + (millis() - rxAtMs) / 1000; // theo gio gateway
  return 0;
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
  tft.print(wifi ? "Wi-Fi OK" : "Chua co Wi-Fi");
  tft.setCursor(8, 308);
  if (!mqtt.connected()) {
    tft.setTextColor(ILI9341_RED);
    tft.print("Chua ket noi MQTT");
  } else if (qrShown) {
    tft.setTextColor(ILI9341_GREEN);
    tft.print("Gateway OK");
  } else {
    tft.setTextColor(ILI9341_YELLOW);
    tft.print("MQTT OK, cho gateway");
  }
}

// ---- MQTT ----
void onMqtt(char* topic, byte* payload, unsigned int len) {
  String body;
  body.reserve(len);
  for (unsigned int i = 0; i < len; i++) body += (char)payload[i];
  int nl = body.indexOf('\n');
  if (nl < 0) return;
  String qr = body.substring(0, nl);
  uint32_t epoch = body.substring(nl + 1).toInt();
  uint32_t step = epoch / STEP_S;

  // Bo qua ma cu (vd. tin "retained" con sot lai khi gateway da tat lau)
  time_t t = time(nullptr);
  if (t > 1700000000 && (uint32_t)t / STEP_S > step + 1) {
    Serial.println("Bo qua ma QR cu: " + qr);
    return;
  }
  rxEpoch = epoch;
  rxAtMs = millis();
  rxStep = step;
  if (qr != currentPayload) {
    currentPayload = qr;
    pendingDraw = true;
  }
}

void mqttEnsure() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  if (millis() - lastMqttTryMs < 3000) return;
  lastMqttTryMs = millis();
  String cid = String("ojt-") + KIOSK_ID + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  if (mqtt.connect(cid.c_str())) {
    mqtt.subscribe((String(PREFIX) + "/qr/" + KIOSK_ID).c_str());
    Serial.println("MQTT: da ket noi, cho ma QR tu gateway...");
  } else {
    Serial.printf("MQTT: loi ket noi (%d)\n", mqtt.state());
  }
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
  drawMessage("Dang tim gateway", "Cho ma QR tu ESP32 trung tam");

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, WIFI_CHANNEL);
  WiFi.setAutoReconnect(true);
  configTime(0, 0, "pool.ntp.org", "time.google.com");

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setBufferSize(512);
  Serial.printf("%s khoi dong\n", KIOSK_ID);
}

void loop() {
  mqttEnsure();
  mqtt.loop();

  if (pendingDraw) {
    pendingDraw = false;
    drawQR(currentPayload);
    qrShown = true;
    Serial.println("QR moi tu gateway: " + currentPayload);
  }

  // Heartbeat de gateway biet kiosk con song
  if (mqtt.connected() && millis() - lastHbMs > 2000) {
    lastHbMs = millis();
    mqtt.publish((String(PREFIX) + "/hb/" + KIOSK_ID).c_str(), "1");
  }

  // Ma da het han ma chua co ma moi -> an QR (gateway tat / mat mang)
  uint32_t epoch = nowEpoch();
  if (qrShown && epoch && (epoch > (rxStep + 1) * STEP_S + GRACE_S)) {
    qrShown = false;
    currentPayload = "";
    drawMessage("MAT KET NOI", "Ma QR het han, cho gateway gui ma moi");
    Serial.println("Ma QR het han, khong co ma moi -> an QR");
  }

  uint32_t sec = millis() / 1000;
  if (sec != lastDrawSecond) {
    lastDrawSecond = sec;
    drawStatus();
  }
  delay(10);
}
