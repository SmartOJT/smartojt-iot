// SmartOJT - ESP32 KIOSK - ban ESP-NOW
// Nhan ma QR cua minh TRUC TIEP tu ESP32 trung tam qua ESP-NOW (khong can router / Internet).
// Kiosk KHONG giu bi mat va KHONG tu tinh QR. Ma het han ma chua co ma moi -> an QR.
// Moi kiosk chi doi KIOSK_ID (hoac build voi -DKIOSK_ID_STR="\"KIOSK-03\"").

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include "qrcode.h"
#include "espnow_msg.h"

#define TFT_SCK  14
#define TFT_MOSI 13
#define TFT_CS   15
#define TFT_DC   27
#define TFT_RST  33
#define TFT_BL   32

#ifndef KIOSK_ID_STR
#define KIOSK_ID_STR "KIOSK-02"
#endif
const char* KIOSK_ID   = KIOSK_ID_STR;
const uint32_t STEP_S  = 30;
const uint32_t GRACE_S = 5;
const long TZ_OFFSET_S = 0;          // gio lay theo gateway
const uint8_t BROADCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);

bool nowOk = false;
String currentPayload = "";
uint32_t rxStep = 0, rxEpoch = 0, rxAtMs = 0, lastHbMs = 0, lastDrawSec = 0, lastRxMs = 0;
bool qrShown = false;

// Callback chay trong task Wi-Fi -> chep goi tin, xu ly trong loop()
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
volatile bool rxPending = false;
QrMsg rxMsg;

void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(QrMsg) || data[0] != MSG_QR) return;
  const QrMsg* m = (const QrMsg*)data;
  if (strncmp(m->kiosk, KIOSK_ID, ID_LEN) != 0) return;     // ma cua kiosk khac -> bo qua
  portENTER_CRITICAL(&mux);
  memcpy(&rxMsg, m, sizeof(QrMsg));
  rxPending = true;
  portEXIT_CRITICAL(&mux);
}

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
  tft.setTextColor(nowOk ? ILI9341_GREEN : ILI9341_RED);
  tft.print(nowOk ? "ESP-NOW OK" : "ESP-NOW LOI");
  tft.setCursor(8, 308);
  bool fresh = lastRxMs && millis() - lastRxMs < 6000;
  tft.setTextColor(fresh ? ILI9341_GREEN : ILI9341_YELLOW);
  tft.print(fresh ? "Gateway OK" : "Cho gateway...");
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
  Serial.printf("[%s] khoi dong, ESP-NOW: %s, MAC %s\n", KIOSK_ID, nowOk ? "OK" : "LOI", WiFi.macAddress().c_str());
}

void loop() {
  if (rxPending) {
    QrMsg m;
    portENTER_CRITICAL(&mux);
    memcpy(&m, &rxMsg, sizeof(m));
    rxPending = false;
    portEXIT_CRITICAL(&mux);
    m.payload[PAYLOAD_LEN - 1] = 0;
    rxEpoch = m.epoch;
    rxAtMs = millis();
    lastRxMs = millis();
    rxStep = m.epoch / STEP_S;
    String p(m.payload);
    if (p != currentPayload) {
      currentPayload = p;
      drawQR(p);
      qrShown = true;
      Serial.printf("[%s] QR moi tu gateway: %s\n", KIOSK_ID, p.c_str());
    }
  }

  if (nowOk && millis() - lastHbMs > 2000) {
    lastHbMs = millis();
    HbMsg hb = {};
    hb.type = MSG_HB;
    strncpy(hb.kiosk, KIOSK_ID, ID_LEN - 1);
    esp_now_send(BROADCAST, (uint8_t*)&hb, sizeof(hb));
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
