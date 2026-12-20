// SmartOJT - ESP32 TRUNG TAM (Gateway) - ban ESP-NOW
// Khong can router / Internet: gateway noi chuyen TRUC TIEP voi kiosk qua song ESP-NOW.
//   - Giu gio (RTC DS1307) va BI MAT cua tung kiosk
//   - Moi 30 giay tinh ma QR moi cho TUNG kiosk; phat lai moi 2 giay (kiosk vao sau van nhan)
//   - Nghe heartbeat cua kiosk de dem kiosk dang online
//   - Chinh no cung la KIOSK-01: tu hien QR cua minh
// Dinh dang QR + chu ky HMAC GIONG HET ban MQTT -> backend kiem tra nhu nhau.

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <RTClib.h>
#include "qrcode.h"      // bo tao QR co san cua ESP32
#include "mbedtls/md.h"
#include "espnow_msg.h"

#define TFT_SCK  14
#define TFT_MOSI 13
#define TFT_CS   15
#define TFT_DC   27
#define TFT_RST  33
#define TFT_BL   32
#define RTC_SDA  21
#define RTC_SCL  22

const char* SELF_ID    = "KIOSK-01";
const uint32_t STEP_S  = 30;
const long TZ_OFFSET_S = 0;          // RTC Wokwi dang giu gio dia phuong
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
const uint8_t BROADCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);
RTC_DS1307 rtc;

bool rtcOk = false, nowOk = false;
uint32_t lastStep = 0, lastSecond = 0, lastSendMs = 0, sentCount = 0;

// Nhan heartbeat trong callback (task Wi-Fi) -> chi ghi vao hang doi nho
volatile bool hbPending = false;
char hbId[ID_LEN];

// SHA-256 cua 2 doan noi tiep (dung mbedtls_md, co o ca core 3.x va 4.x)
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

// HMAC-SHA256 theo RFC 2104: H((K^opad) || H((K^ipad) || msg))
String hmacHex(const char* secret, const String& msg) {
  uint8_t key[64] = {0}, ipad[64], opad[64], inner[32], out[32];
  size_t kl = strlen(secret);
  if (kl > 64) { sha256_2((const uint8_t*)secret, kl, nullptr, 0, key); } else { memcpy(key, secret, kl); }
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

void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(HbMsg) || data[0] != MSG_HB) return;
  const HbMsg* m = (const HbMsg*)data;
  memcpy(hbId, m->kiosk, ID_LEN);
  hbId[ID_LEN - 1] = 0;
  hbPending = true;
}

void sendAll(uint32_t epoch) {
  uint32_t step = epoch / STEP_S;
  for (int i = 1; i < KIOSK_COUNT; i++) {          // kiosks[0] la chinh gateway
    QrMsg m = {};
    m.type = MSG_QR;
    strncpy(m.kiosk, kiosks[i].id, ID_LEN - 1);
    strncpy(m.payload, qrPayload(kiosks[i], step).c_str(), PAYLOAD_LEN - 1);
    m.epoch = epoch;
    esp_now_send(BROADCAST, (uint8_t*)&m, sizeof(m));
    delay(3);
  }
  sentCount++;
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
  tft.setTextColor(nowOk ? ILI9341_GREEN : ILI9341_RED);
  tft.print(nowOk ? "ESP-NOW OK" : "ESP-NOW LOI");
  tft.setTextColor(ILI9341_YELLOW);
  tft.print("   Kiosk online: ");
  tft.print(onlineCount());
  tft.setCursor(8, 308);
  tft.setTextColor(rtcOk ? ILI9341_GREEN : ILI9341_RED);
  tft.print(rtcOk ? "RTC OK" : "RTC LOI");
}

void setup() {
  Serial.begin(115200);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  hspi.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  tft.begin();
  tft.fillScreen(ILI9341_BLACK);
  tft.fillRect(0, 0, 240, 34, ILI9341_DARKGREEN);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 9);
  tft.print("GATEWAY KIOSK-01");

  Wire.begin(RTC_SDA, RTC_SCL);
  rtcOk = rtc.begin();
  Serial.printf("[GW] RTC: %s\n", rtcOk ? "OK" : "khong tim thay");

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  nowOk = esp_now_init() == ESP_OK;
  if (nowOk) {
    esp_now_register_recv_cb(onRecv);
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, BROADCAST, 6);
    peer.channel = ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    nowOk = esp_now_add_peer(&peer) == ESP_OK;
  }
  Serial.printf("[GW] ESP-NOW: %s, MAC %s\n", nowOk ? "OK" : "LOI", WiFi.macAddress().c_str());
}

// ---- Mo phong mat nguon gateway: go "OFF" / "ON" vao Serial cua gateway ----
// OFF: ngung phat ESP-NOW, tat man hinh (giong rut dien). ON: khoi dong lai nhu vua cap dien.
bool powered = true;
String serialLine;

void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\r' && c != '\n') { serialLine += c; continue; }
    serialLine.trim();
    serialLine.toUpperCase();
    if (serialLine == "OFF" && powered) {
      powered = false;
      digitalWrite(TFT_BL, LOW);
      tft.fillScreen(ILI9341_BLACK);
      Serial.println("[GW] TAT GATEWAY (mo phong mat nguon) - ngung phat ma");
    } else if (serialLine == "ON" && !powered) {
      powered = true;
      for (int i = 0; i < KIOSK_COUNT; i++) kiosks[i].lastSeenMs = 0;
      digitalWrite(TFT_BL, HIGH);
      tft.fillScreen(ILI9341_BLACK);
      tft.fillRect(0, 0, 240, 34, ILI9341_DARKGREEN);
      tft.setTextColor(ILI9341_WHITE);
      tft.setTextSize(2);
      tft.setCursor(8, 9);
      tft.print("GATEWAY KIOSK-01");
      lastStep = 0;                                   // ve lai QR va gui ma ngay
      Serial.println("[GW] BAT GATEWAY - phat ma lai");
    }
    serialLine = "";
  }
}

void loop() {
  handleSerial();
  if (!powered) { hbPending = false; delay(20); return; }
  if (hbPending) {
    hbPending = false;
    for (int i = 1; i < KIOSK_COUNT; i++) {
      if (strcmp(hbId, kiosks[i].id) == 0) {
        if (!kiosks[i].lastSeenMs || millis() - kiosks[i].lastSeenMs > ONLINE_TIMEOUT_MS)
          Serial.printf("[GW] Kiosk online: %s\n", kiosks[i].id);
        kiosks[i].lastSeenMs = millis();
      }
    }
  }

  uint32_t epoch = nowEpoch();
  if (epoch == 0) { delay(100); return; }
  uint32_t step = epoch / STEP_S;
  if (step != lastStep) {
    lastStep = step;
    String p = qrPayload(kiosks[0], step);
    drawQR(p);
    Serial.println("[GW] QR KIOSK-01: " + p);
    for (int i = 1; i < KIOSK_COUNT; i++)
      Serial.println("[GW] gui " + String(kiosks[i].id) + ": " + qrPayload(kiosks[i], step));
    lastSendMs = 0;                                  // gui ngay khi doi luot
  }
  if (nowOk && millis() - lastSendMs >= RESEND_MS) {
    lastSendMs = millis();
    sendAll(epoch);
  }
  if (epoch != lastSecond) {
    lastSecond = epoch;
    drawStatus(epoch);
  }
  delay(5);
}
