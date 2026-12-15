#ifndef __DEVICE_H__
#define __DEVICE_H__

#include <Arduino.h>
#include <TFT_eSPI.h>

enum AppState {
  IDLE,
  SELECT_PURPOSE,
  WAIT_CARD_BORROW
};

enum PrinterTestState {
  PT_START,
  PT_TAPOUT_DONE,
  PT_BORROW_TYPE,
  PT_BORROW_CARD_WAIT,
  PT_CARD_TAPPED,
  PT_LARGE_SCAN_WAIT,
  PT_PURPOSE,
  PT_MATERIAL,
  PT_DURATION,
  PT_WEIGHT,
  PT_CONFIRM,
  PT_DONE,
  PT_HANDHELD_SCAN,
  PT_HANDHELD_LIST,
  PT_HANDHELD_DONE,
  PT_RETURN_SCAN,
  PT_RETURN_LIST,
  PT_RETURN_DONE
};

enum BorrowTargetType {
  BORROW_NONE = 0,
  BORROW_HANDHELD,
  BORROW_LARGE
};

// PN532 I2C: 3.3V, common GND, SDA=21, SCL=22.
// The pinned Adafruit driver polls I2C status; IRQ is optional.
#define PN532_SDA   21
#define PN532_SCL   22
#define PN532_IRQ   4
// GPIO2 is TFT_DC and GPIO3 is USB Serial RX. GPIO17 is unused in this build.
// Leave the PN532 reset connection open unless the board exposes RSTPD_N (input).
// Do NOT connect the module's RSTO (reset output) to this output.
#define PN532_RESET 17
#define PN532_I2C_FREQ 100000
#define PN532_CARD_INTERVAL_MS 2000
#define PN532_ABSENCE_MS 1000

#define BUZZER_PIN 25
#define BUZZER_PASSIVE 0  // 0 = active buzzer; 1 = passive buzzer (PWM)
#define BUZZER_ACTIVE_LEVEL HIGH

static const char* PRINTER_PURPOSES[5] = {
  "Project Assignment (Tugas Rancang)",
  "Personal Project",
  "Competitions",
  "Lab Assistant Projects",
  "Organization Projects"
};

struct PrinterTestSession {
  String cardUid;
  String nim;
  String studentName;
  bool wasCheckedIn;
  String toolId;
  String printerName;
  int purposeIndex;   // 1..5, 0 = unset
  String material;     // "PLA", "PETG", "TPU"
  int hours;
  int minutes;
  int grams;
  String submittedAt;
};

// Queue is deliberately bounded for the ESP32 heap and the TFT list.
static const int MAX_HANDHELD_TOOLS = 12;
struct HandheldTool {
  String barcode;
  String name;
  String status;
  String borrowerID;
  String borrowerName;
};

#endif
