// Goi tin ESP-NOW dung chung cho gateway va kiosk (phai giong nhau o ca 2 ben)
#pragma once
#include <stdint.h>

#define ESPNOW_CHANNEL 1
#define ID_LEN 12
#define PAYLOAD_LEN 48

enum : uint8_t { MSG_QR = 1, MSG_HB = 2 };

// gateway -> kiosk: ma QR cua 1 kiosk (phat broadcast, kiosk tu loc theo ID)
typedef struct __attribute__((packed)) {
  uint8_t  type;                 // MSG_QR
  char     kiosk[ID_LEN];        // "KIOSK-02"
  char     payload[PAYLOAD_LEN]; // "OJT|KIOSK-02|<step>|<hmac16>"
  uint32_t epoch;                // gio cua gateway luc gui
} QrMsg;

// kiosk -> gateway: "toi con song"
typedef struct __attribute__((packed)) {
  uint8_t type;                  // MSG_HB
  char    kiosk[ID_LEN];
} HbMsg;
