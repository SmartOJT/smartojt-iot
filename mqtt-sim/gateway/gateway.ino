// SmartOJT - ESP32 TRUNG TAM (Gateway) - ban Wi-Fi + MQTT
//   - Giu gio (NTP, mat mang thi RTC) va BI MAT cua tung kiosk
//   - Moi 30 giay tinh ma QR moi cho TUNG kiosk; phat lai moi 2 giay qua MQTT:
//       topic   <PREFIX>/qr/<KIOSK_ID>     noi dung: <payload QR>\n<epoch cua gateway>
//   - Nghe heartbeat <PREFIX>/hb/<KIOSK_ID> de dem kiosk dang online
//   - Chinh no cung la KIOSK-01: tu hien QR cua minh
//   - Go "OFF" / "ON" vao Serial: mo phong mat nguon / cap nguon lai (chi de test)

#include <WiFi.h>
#include <PubSubClient.h>
#include <SPI.h>
#include <Wire.h>
#include <time.h>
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

const char* WIFI_SSID = "Wokwi-GUEST";         // phan cung that: Wi-Fi cua cong ty
const char* WIFI_PASS = "";
const int   WIFI_CHANNEL = 6;                   // Wokwi-GUEST kenh 6; phan cung that: 0
const char* MQTT_HOST = "broker.hivemq.com";   // test; that: broker noi bo + TLS
const int   MQTT_PORT = 1883;
const char* PREFIX    = "smartojt-sim-q8v3";

const char* SELF_ID    = "KIOSK-01";
const uint32_t STEP_S  = 30;
const long TZ_OFFSET_S = 7 * 3600;
const uint32_t RESEND_MS = 2000;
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
WiFiClient net;
PubSubClient mqtt(net);

bool rtcOk = false, rtcSynced = false, powered = true;
uint32_t lastStep = 0, lastSecond = 0, lastMqttTryMs = 0, lastSendMs = 0;
String serialLine;

// ---- HMAC-SHA256 (RFC 2104), chay duoc tren core ESP32 3.x va 4.x ----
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

uint32_t nowEpoch() {
  time_t t = time(nullptr);
  if (t > 1700000000) return (uint32_t)t;
  if (rtcOk) return rtc.now().unixtime();
  return 0;
}

int onlineCount() {
  int n = 0;
  for (int i = 1; i < KIOSK_COUNT; i++)
    if (kiosks[i].lastSeenMs && millis() - kiosks[i].lastSeenMs < ONLINE_TIMEOUT_MS) n++;
  return n;
}

// ---- MQTT ----
void onMqtt(char* topic, byte* payload, unsigned int len) {
  String t(topic), hb = String(PREFIX) + "/hb/";
  if (!t.startsWith(hb)) return;
  String id = t.substring(hb.length());
  for (int i = 1; i < KIOSK_COUNT; i++) {
    if (id == kiosks[i].id) {
      if (!kiosks[i].lastSeenMs || millis() - kiosks[i].lastSeenMs > ONLINE_TIMEOUT_MS)
        Serial.println("[GW] Kiosk online: " + id);
      kiosks[i].lastSeenMs = millis();
    }
  }
}

void mqttEnsure() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  if (millis() - lastMqttTryMs < 3000) return;
  lastMqttTryMs = millis();
  String cid = String("ojt-gw-") + String((uint32_t)ESP.getEfuseMac(), HEX) + "-" + String(esp_random() & 0xffff, HEX);
  if (mqtt.connect(cid.c_str())) {
    mqtt.subscribe((String(PREFIX) + "/hb/+").c_str());
    lastSendMs = 0;
    Serial.println("[GW] MQTT: da ket noi broker");
  } else {
    Serial.printf("[GW] MQTT: loi ket noi (%d)\n", mqtt.state());
  }
}

void sendAll(uint32_t epoch) {
  uint32_t step = epoch / STEP_S;
  for (int i = 1; i < KIOSK_COUNT; i++) {          // kiosks[0] la chinh gateway
    String topic = String(PREFIX) + "/qr/" + kiosks[i].id;
    String msg = qrPayload(kiosks[i], step) + "\n" + String(epoch);
    mqtt.publish(topic.c_str(), msg.c_str());
  }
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
  if (epoch) {
    uint32_t l = epoch + TZ_OFFSET_S;
    char buf[24];
    sprintf(buf, "%02lu:%02lu:%02lu  %lus", (unsigned long)(l / 3600) % 24, (unsigned long)(l / 60) % 60,
            (unsigned long)l % 60, (unsigned long)(STEP_S - epoch % STEP_S));
    tft.print(buf);
  } else {
    tft.print("Chua co gio!");
  }
  tft.setTextSize(1);
  tft.setCursor(8, 296);
  tft.setTextColor(mqtt.connected() ? ILI9341_GREEN : ILI9341_RED);
  tft.print(mqtt.connected() ? "MQTT OK" : "MQTT mat ket noi");
  tft.setTextColor(ILI9341_YELLOW);
  tft.print("   Kiosk online: ");
  tft.print(onlineCount());
  tft.setCursor(8, 308);
  bool wifi = WiFi.status() == WL_CONNECTED;
  tft.setTextColor(wifi ? ILI9341_GREEN : ILI9341_RED);
  tft.print(wifi ? "Wi-Fi OK" : "Wi-Fi mat (dung RTC)");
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
      mqtt.disconnect();
      digitalWrite(TFT_BL, LOW);
      tft.fillScreen(ILI9341_BLACK);
      Serial.println("[GW] TAT GATEWAY (mo phong mat nguon) - ngung phat ma");
    } else if (serialLine == "ON" && !powered) {
      powered = true;
      for (int i = 0; i < KIOSK_COUNT; i++) kiosks[i].lastSeenMs = 0;
      digitalWrite(TFT_BL, HIGH);
      drawHeader();
      lastStep = 0;
      lastMqttTryMs = 0;
      Serial.println("[GW] BAT GATEWAY - phat ma lai");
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

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, WIFI_CHANNEL);
  WiFi.setAutoReconnect(true);
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setBufferSize(512);
}

void loop() {
  handleSerial();
  if (!powered) { delay(20); return; }
  mqttEnsure();
  mqtt.loop();

  if (!rtcSynced && rtcOk && time(nullptr) > 1700000000) {
    rtc.adjust(DateTime((uint32_t)time(nullptr)));
    rtcSynced = true;
    Serial.println("[GW] Da dong bo RTC theo NTP");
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
      lastSendMs = 0;
    }
    if (mqtt.connected() && (lastSendMs == 0 || millis() - lastSendMs >= RESEND_MS)) {
      lastSendMs = millis();
      sendAll(epoch);
    }
  }
  if (epoch != lastSecond) {
    lastSecond = epoch;
    drawStatus(epoch);
  }
  delay(5);
}
