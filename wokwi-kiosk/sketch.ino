// SmartOJT kiosk - ban mo phong Wokwi
// ESP32 + man ILI9341 (HSPI) + RTC (I2C) + mang LAN W5500 (VSPI) hoac Wi-Fi
// Hien thi ma QR dong: OJT|<kioskId>|<step>|<hmac>, doi moi 30 giay.
//
// CHON MANG:
//   - Chay tren Wokwi  : de nguyen (dung Wi-Fi "Wokwi-GUEST", Wokwi khong co W5500)
//   - Phan cung that   : bo comment dong #define USE_ETHERNET ben duoi
//                        (ESP32 + W5500 cam cap LAN vao router)

// #define USE_ETHERNET

#include <WiFi.h>
#ifdef USE_ETHERNET
#include <ETH.h>
#endif
#include <SPI.h>
#include <Wire.h>
#include <time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <RTClib.h>
#include "qrcode.h"   // bo tao QR co san cua ESP32
#include "mbedtls/md.h"

// ---- Chan ket noi (giong so do phan cung that) ----
#define TFT_SCK  14
#define TFT_MOSI 13
#define TFT_CS   15
#define TFT_DC   27
#define TFT_RST  33
#define TFT_BL   32
#define RTC_SDA  21
#define RTC_SCL  22
// W5500 tren bus VSPI (chi dung khi USE_ETHERNET)
#define ETH_SCK  18
#define ETH_MISO 19
#define ETH_MOSI 23
#define ETH_CS   5
#define ETH_INT  4    // khong dung GPIO 34-39: chan chi-nhap, khong co keo len noi
#define ETH_RST  25

// ---- Cau hinh kiosk ----
const char* KIOSK_ID   = "KIOSK-01";
const char* SECRET     = "demo-secret-change-me";  // that: cap khi admin dang ky kiosk
const uint32_t STEP_S  = 30;                         // QR doi moi 30 giay
const long TZ_OFFSET_S = 7 * 3600;                   // gio Viet Nam

SPIClass hspi(HSPI);
Adafruit_ILI9341 tft(&hspi, TFT_DC, TFT_CS, TFT_RST);
RTC_DS1307 rtc;

bool rtcOk = false;
bool netUp = false;            // co IP tren LAN hoac Wi-Fi
bool rtcSynced = false;        // da ghi gio NTP vao RTC chua
bool netHwOk = true;           // module mang khoi dong duoc khong (W5500 co tra loi)
uint32_t lastStep = 0;
uint32_t lastSecond = 0;

// HMAC-SHA256(SECRET, msg), lay 8 byte dau dang hex (16 ky tu)
String hmacHex(const String& msg) {
  uint8_t out[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&ctx, (const unsigned char*)SECRET, strlen(SECRET));
  mbedtls_md_hmac_update(&ctx, (const unsigned char*)msg.c_str(), msg.length());
  mbedtls_md_hmac_finish(&ctx, out);
  mbedtls_md_free(&ctx);
  char hex[17];
  for (int i = 0; i < 8; i++) sprintf(hex + i * 2, "%02x", out[i]);
  return String(hex);
}

// ---- Lop mang: cung mot giao dien cho LAN (W5500) va Wi-Fi ----
#ifdef USE_ETHERNET
const char* NET_NAME = "LAN";
#else
const char* NET_NAME = "Wi-Fi";
#endif

// Su kien mang: chi dung de ghi log va dat hostname.
// Trang thai co mang hay khong duoc kiem tra truc tiep trong netPoll() cho chac chan.
void onNetEvent(arduino_event_id_t event) {
  switch (event) {
#ifdef USE_ETHERNET
    case ARDUINO_EVENT_ETH_START:
      ETH.setHostname("ojt-kiosk-01");
      break;
    case ARDUINO_EVENT_ETH_CONNECTED:
      Serial.println("LAN: da cam cap, dang xin IP tu router...");
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      Serial.println("LAN: mat link (rut cap / router tat)");
      break;
#endif
    default:
      break;
  }
}

void netBegin() {
#ifdef USE_ETHERNET
  WiFi.onEvent(onNetEvent);
  netHwOk = ETH.begin(ETH_PHY_W5500, 1, ETH_CS, ETH_INT, ETH_RST,
                      SPI3_HOST, ETH_SCK, ETH_MISO, ETH_MOSI);
  if (!netHwOk) Serial.println("LAN: KHONG tim thay W5500 - kiem tra day SPI, nguon 3V3, chan CS/RST");
#else
  WiFi.begin("Wokwi-GUEST", "", 6);
#endif
}

// Kiem tra truc tiep: dang co IP tren LAN / Wi-Fi khong. In log khi trang thai doi.
void netPoll() {
#ifdef USE_ETHERNET
  bool up = netHwOk && ETH.linkUp() && ETH.localIP() != IPAddress(0, 0, 0, 0);
  IPAddress ip = ETH.localIP();
#else
  bool up = WiFi.status() == WL_CONNECTED;
  IPAddress ip = WiFi.localIP();
#endif
  if (up != netUp) {
    netUp = up;
    if (up) Serial.printf("%s: co mang, IP %s\n", NET_NAME, ip.toString().c_str());
    else    Serial.printf("%s: mat mang, chuyen sang gio RTC\n", NET_NAME);
  }
}

// Gio hien tai (epoch UTC): uu tien NTP, mat mang thi doc RTC
uint32_t nowEpoch() {
  time_t t = time(nullptr);
  if (t > 1700000000) return (uint32_t)t;
  if (rtcOk) return rtc.now().unixtime();
  return 0;
}

// Dung bo tao QR co san trong ESP32 (esp_qrcode), khong can thu vien ngoai.
// Luu y: KHONG cai thu vien "QRCode" (ricmoo) vi trung ten qrcode.h voi ESP32 core.
void drawQRModules(esp_qrcode_handle_t qr) {
  const int n = esp_qrcode_get_size(qr);  // version 4 -> 33x33 module
  const int scale = 6;
  const int size = n * scale;             // 198 px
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
  tft.setCursor(8, 300);
  tft.setTextColor(netUp ? ILI9341_GREEN : ILI9341_RED);
  tft.print("Mang: ");
  tft.print(NET_NAME);
  if (!netHwOk)   tft.print(" LOI MODULE");
  else if (netUp) tft.print(" OK");
  else            tft.print(" OFFLINE (dung RTC)");
  tft.setTextColor(ILI9341_LIGHTGREY);
  tft.print(rtcOk ? "  RTC: OK" : "  RTC: LOI");
}

void setup() {
  Serial.begin(115200);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);

  hspi.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  tft.begin();
  tft.setRotation(0);                 // doc 240x320
  tft.fillScreen(ILI9341_BLACK);
  drawHeader();
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 120);
  tft.print("Dang ket noi...");

  Wire.begin(RTC_SDA, RTC_SCL);
  rtcOk = rtc.begin();
  Serial.printf("RTC: %s\n", rtcOk ? "OK" : "khong tim thay");

  netBegin();
  configTime(0, 0, "pool.ntp.org", "time.google.com");  // SNTP tu dong dong bo khi co mang
  for (int i = 0; i < 120 && !netUp && netHwOk; i++) { delay(250); netPoll(); }  // cho toi da ~30 giay
  if (!netUp) Serial.printf("%s: chua co mang, tam dung gio RTC\n", NET_NAME);

  tft.fillRect(0, 34, 240, 234, ILI9341_BLACK);
}

void loop() {
  netPoll();
  // Lan dau lay duoc gio NTP thi ghi vao RTC (de dung khi mat mang)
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
      String base = String("OJT|") + KIOSK_ID + "|" + step;
      String payload = base + "|" + hmacHex(base);
      drawQR(payload);
      Serial.println("QR moi: " + payload);
    }
  }

  if (epoch != lastSecond) {
    lastSecond = epoch;
    drawStatus(epoch);
  }
  delay(100);
}
