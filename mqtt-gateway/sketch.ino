// SmartOJT - ESP32 TRUNG TAM (Gateway) - ban MQTT
// "Bo nao" cua mang kiosk:
//   - Giu gio (NTP, mat mang thi RTC) va BI MAT cua tung kiosk
//   - Moi 30 giay tinh ma QR moi cho TUNG kiosk va gui qua MQTT:
//       topic  <PREFIX>/qr/<KIOSK_ID>   (retained -> kiosk vao sau van nhan ngay)
//       noi dung: <payload QR>\n<epoch>
//   - Nghe heartbeat <PREFIX>/hb/<KIOSK_ID> de dem kiosk dang online
//   - Chinh no cung la KIOSK-01: tu hien QR cua minh
//
// Test tren Wokwi: dung broker MQTT cong cong qua Internet (moi tab Wokwi la 1 ESP32).
// Phan cung that: doi MQTT_HOST sang broker noi bo (Mosquitto tren laptop/backend).

#include <WiFi.h>
#include <PubSubClient.h>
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

// ---- Mang + MQTT ----
const char* WIFI_SSID = "Wokwi-GUEST";        // phan cung that: Wi-Fi cua cong ty
const char* WIFI_PASS = "";
const int   WIFI_CHANNEL = 6;                  // Wokwi-GUEST o kenh 6; phan cung that: 0 (tu do)
const char* MQTT_HOST = "broker.hivemq.com";  // broker test cong cong; that: broker cua nhom
const int   MQTT_PORT = 1883;
const char* PREFIX    = "smartojt-demo-k7q2"; // doi chuoi nay neu nhom khac cung test

// ---- QR ----
const char* SELF_ID    = "KIOSK-01";
const uint32_t STEP_S  = 30;
const long TZ_OFFSET_S = 7 * 3600;

// Bi mat cua tung kiosk: CHI gateway giu. That: backend cap khi admin dang ky kiosk.
struct KioskInfo { const char* id; const char* secret; uint32_t lastSeenMs; };
KioskInfo kiosks[] = {
  { "KIOSK-01", "secret-kiosk-01", 0 },
  { "KIOSK-02", "secret-kiosk-02", 0 },
  { "KIOSK-03", "secret-kiosk-03", 0 },
  { "KIOSK-04", "secret-kiosk-04", 0 },
};
const int KIOSK_COUNT = sizeof(kiosks) / sizeof(kiosks[0]);
const uint32_t ONLINE_TIMEOUT_MS = 8000;   // khong nghe heartbeat 8s -> offline

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);
RTC_DS1307 rtc;
WiFiClient net;
PubSubClient mqtt(net);

bool rtcOk = false;
bool rtcSynced = false;
uint32_t lastStep = 0;
uint32_t lastSecond = 0;
uint32_t lastMqttTryMs = 0;
uint32_t publishedStep = 0;      // buoc QR da gui thanh cong qua MQTT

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

String qrPayload(const KioskInfo& k, uint32_t step) {
  String base = String("OJT|") + k.id + "|" + step;
  return base + "|" + hmacHex(k.secret, base);
}

int onlineCount() {
  int n = 0;
  for (int i = 0; i < KIOSK_COUNT; i++) {
    if (String(kiosks[i].id) == SELF_ID) continue;
    if (kiosks[i].lastSeenMs && millis() - kiosks[i].lastSeenMs < ONLINE_TIMEOUT_MS) n++;
  }
  return n;
}

// ---- MQTT ----
void onMqtt(char* topic, byte* payload, unsigned int len) {
  // <PREFIX>/hb/<KIOSK_ID>
  String t(topic);
  String hbPrefix = String(PREFIX) + "/hb/";
  if (!t.startsWith(hbPrefix)) return;
  String id = t.substring(hbPrefix.length());
  for (int i = 0; i < KIOSK_COUNT; i++) {
    if (id == kiosks[i].id) {
      if (!kiosks[i].lastSeenMs || millis() - kiosks[i].lastSeenMs > ONLINE_TIMEOUT_MS)
        Serial.println("Kiosk online: " + id);
      kiosks[i].lastSeenMs = millis();
    }
  }
}

void mqttEnsure() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  if (millis() - lastMqttTryMs < 3000) return;
  lastMqttTryMs = millis();
  String cid = String("ojt-gw-") + String((uint32_t)ESP.getEfuseMac(), HEX);
  if (mqtt.connect(cid.c_str())) {
    mqtt.subscribe((String(PREFIX) + "/hb/+").c_str());
    publishedStep = 0;   // vua (ket noi lai) -> gui lai QR ngay
    Serial.println("MQTT: da ket noi broker");
  } else {
    Serial.printf("MQTT: loi ket noi (%d)\n", mqtt.state());
  }
}

// Gui QR cua buoc hien tai cho moi kiosk (retained)
void publishAll(uint32_t epoch) {
  uint32_t step = epoch / STEP_S;
  for (int i = 0; i < KIOSK_COUNT; i++) {
    String topic = String(PREFIX) + "/qr/" + kiosks[i].id;
    String msg = qrPayload(kiosks[i], step) + "\n" + String(epoch);
    mqtt.publish(topic.c_str(), msg.c_str(), true);
  }
  publishedStep = step;
  Serial.printf("Da gui QR buoc %lu cho %d kiosk\n", (unsigned long)step, KIOSK_COUNT);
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

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, WIFI_CHANNEL);
  WiFi.setAutoReconnect(true);
  configTime(0, 0, "pool.ntp.org", "time.google.com");

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setBufferSize(512);

  tft.fillRect(0, 34, 240, 234, ILI9341_BLACK);
}

void loop() {
  mqttEnsure();
  mqtt.loop();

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
      String payload = qrPayload(kiosks[0], step);   // kiosks[0] = SELF_ID
      drawQR(payload);
      Serial.println("QR " + String(SELF_ID) + ": " + payload);
    }
    if (mqtt.connected() && publishedStep != step) publishAll(epoch);
  }
  if (epoch != lastSecond) {
    lastSecond = epoch;
    drawStatus(epoch);
  }
  delay(5);
}
