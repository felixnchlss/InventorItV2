#include <Arduino.h>
#include <esp_system.h>
#include <limits.h>
#include "time.h"
#include <TFT_eSPI.h>
#include <Wire.h>
#include <BluetoothSerial.h>
#include <atomic>
#include <Adafruit_PN532.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <string.h>
#include "device.h"
#include "gateway_client.h"
#pragma message("InventorIt V9.3 UI workflow: Bodmer TFT + C3 application RPC")
#if !defined(INVENTORIT_GATEWAY_API_VERSION) || INVENTORIT_GATEWAY_API_VERSION != 9
#error "Incorrect InventorIt gateway API version; use the V9 files."
#endif
#include "touch.h"
#include "pn532_bus.h"
#include "buzzer.h"

// Clock is synchronized by the C3 UART gateway.

static const unsigned long TAP_STATUS_DURATION_MS = 3000;
static const unsigned long DONE_SCREEN_DURATION_MS = 4000;

static TFT_eSPI tft = TFT_eSPI();
// RFID is the sole owner of Wire and the PN532 object. Only loop() runs
// the original command handler, draws to TFT, and calls Firebase.
static QueueHandle_t rfidEvents = nullptr;
static BluetoothSerial bt;
static uint8_t scannerMAC[6]={0xAA,0xA8,0xA0,0x02,0xCC,0x25};
static QueueHandle_t btEvents=nullptr;
static TaskHandle_t btWorker=nullptr;
static std::atomic<bool> btUsable{false};
struct BarcodeEvent { char code[65]; uint32_t at; };

static TaskHandle_t rfidWorker = nullptr;
static std::atomic<bool> rfidReady{false}, rfidFirstAttemptDone{false};
static std::atomic<unsigned> rfidErrors{0}, rfidCards{0}, rfidFirmware{0};
struct RfidEvent {
  char uid[21]; // Up to 10 bytes in uppercase hexadecimal, plus NUL
  uint32_t detectedAt;
};
static PrinterTestState currentState = PT_START;
static BorrowTargetType borrowTarget = BORROW_NONE;
static bool purposeForBorrowAfterCheckIn = false;
static int attendancePurposeIndex = 0; // Separate from printer session.purposeIndex.
static PrinterTestSession session;
static int selectedMaterialIdx = 0; // 0: PLA, 1: PETG, 2: TPU
static String statusMsg = "";
static unsigned long doneShownAt = 0;
static bool firebaseInitialized = false;
static bool cardVerified = false;
static HandheldTool toolQueue[MAX_HANDHELD_TOOLS];
static int toolCount = 0, toolPage = 0;
static const int TOOLS_PER_PAGE = 4;
static String pendingBatchId = ""; // Nonempty only when commit acknowledgement was lost.
static bool submittingTools = false;
static int savedTools = 0;
static bool keyboardOpen = false;
static String keyboardInput;
static String weightInput;
static uint32_t inputWindowStarted = 0;
static PrinterTestState lastRenderedState = PT_START;
static void handleCommand(String cmd);
static void drawBarcodeKeyboard();


static const int MATERIAL_COUNT = 3;
static const char* PRINTER_MATERIALS[MATERIAL_COUNT] = {
  "PLA",
  "PETG",
  "TPU"
};

static bool isNetReady() {
  return firebaseInitialized && Gateway_Ready();
}

static String getDateStr() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 20)) return "";
  char buf[11];
  strftime(buf, sizeof(buf), "%Y-%m-%d", &timeinfo);
  return String(buf);
}

static String getSubmitTimestampStr() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 20)) {
    return "millis:" + String(millis());
  }
  char buf[25];
  strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &timeinfo);
  return String(buf);
}

static String getPrinterNameFromDbOrFallback(const String& toolId) {
  String fallback = (toolId == "MK4001" || toolId == "MK4002") ? "Prusa MK4 3D Printer" : ("3D Printer " + toolId);
  String name;
  if (isNetReady() && Gateway_PrinterName(toolId, name) && name.length()) return name;
  return fallback;
}
static bool pushLogToRealtimeDb(const PrinterTestSession& data, String& outError) {
  if (!isNetReady()) { outError="C3 gateway not ready"; return false; }
  if (!cardVerified || !data.nim.length()) { outError="Verified card required"; return false; }
  return Gateway_PrinterLog(data, outError);
}

// ============================================================================
// INVENTORIT UI V4 - 480 x 320 landscape (ILI9488, rotation 3)
// Uses only fonts already enabled in platformio.ini: GLCD, Font 2, Font 4.
// Touch buttons/keypad route into the existing Serial command handler.
// ============================================================================
namespace UI {
  constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  }
  constexpr int W = 480, H = 320, M = 12, FOOT = 284;
  constexpr uint16_t BG = rgb(255, 255, 255); // #FFFFFF
  constexpr uint16_t CHARCOAL = rgb(58, 58, 58); // #3A3A3A
  constexpr uint16_t RED = rgb(238, 77, 77); // #EE4D4D
  constexpr uint16_t BLUE = rgb(51, 153, 255); // #3399FF
  constexpr uint16_t YELLOW = rgb(255, 221, 0); // #FFDD00
  constexpr uint16_t PANEL = BG;
  constexpr uint16_t HEADER = CHARCOAL;
  constexpr uint16_t BORDER = CHARCOAL;
  constexpr uint16_t TEXT = CHARCOAL;
  constexpr uint16_t MUTED = CHARCOAL;
  constexpr uint16_t ACCENT = BLUE;
  constexpr uint16_t PRIMARY = BLUE;
  constexpr uint16_t SELECTED = BLUE;
  constexpr uint16_t SELECTED_BG = BG;
  constexpr uint16_t AMBER = YELLOW;
  constexpr uint16_t ERROR_BG = YELLOW;
}

static void uiText(String value, int x, int y, int maxWidth,
                   uint16_t fg, uint16_t bg, uint8_t font = 4,
                   uint8_t size = 1, uint8_t datum = MC_DATUM) {
  tft.setTextSize(size);
  tft.setTextFont(font);
  while (tft.textWidth(value, font) > maxWidth && size > 1) {
    --size;
    tft.setTextSize(size);
  }
  if (tft.textWidth(value, font) > maxWidth && font != 2) {
    font = 2;
    tft.setTextFont(font);
  }
  if (tft.textWidth(value, font) > maxWidth) {
    while (value.length() && tft.textWidth(value + "...", font) > maxWidth) {
      value.remove(value.length() - 1);
    }
    value += "...";
  }
  tft.setTextDatum(datum);
  tft.setTextColor(fg, bg);
  tft.drawString(value, x, y, font);
  tft.setTextSize(1);
}

static void uiPanel(int x, int y, int w, int h, uint16_t fill,
                    uint16_t border, int radius = 9) {
  tft.fillRoundRect(x, y, w, h, radius, fill);
  tft.drawRoundRect(x, y, w, h, radius, border);
}

// Attendance IDs match the original InventorIt V1/V4 menu (1..5).
static const char* UI_ATTENDANCE_PURPOSES[5] = {
  "Prototyping & Development", "Educational Workshops",
  "Research & Experimentation", "Learning & Discussion",
  "Collaborative Projects"
};
// Printer IDs remain identical to the existing C3 database mapping.
static const char* UI_PRINTER_PURPOSES[5] = {
  "Project Assignment", "Personal Project", "Competitions",
  "Lab Assistant Projects", "Organization Projects"
};

static bool isPrinterPurpose() {
  return borrowTarget == BORROW_LARGE && session.toolId.length() > 0;
}

static void uiFooter(const String& command) {
  using namespace UI;
  const bool error = statusMsg.length() > 0;
  const uint16_t bg = error ? ERROR_BG : HEADER;
  tft.fillRect(0, FOOT, W, H - FOOT, bg);
  tft.drawFastHLine(0, FOOT, W, error ? RED : BLUE);
  if (error) {
    uiText(statusMsg, W / 2, FOOT + 9, W - 20, CHARCOAL, bg, 2);
    uiText(command, W / 2, FOOT + 26, W - 20, CHARCOAL, bg, 2);
  } else {
    uiText(command, W / 2, FOOT + 18, W - 24, TFT_WHITE, bg, 4);
  }
}

static void uiActions(const char* left, const char* right) {
  using namespace UI;
  const bool notice = statusMsg.length() > 0;
  const uint16_t bg = notice ? ERROR_BG : HEADER;
  tft.fillRect(0, FOOT, W, H - FOOT, bg);
  if (notice) uiText(statusMsg, W / 2, FOOT + 8, W - 16, CHARCOAL, bg, 2);
  int top = notice ? FOOT + 17 : FOOT + 1;
  int h = H - top - 1;
  const uint8_t font = notice ? 2 : 4;
  uiPanel(3, top, 234, h, HEADER, BORDER, 4);
  uiPanel(243, top, 234, h, BLUE, BLUE, 4);
  uiText(left, 120, top + h / 2, 222, TFT_WHITE, HEADER, font);
  uiText(right, 360, top + h / 2, 222, CHARCOAL, BLUE, font);
}

// Draw immediate feedback before synchronous RPC; no database call or state
// transition is performed here. Success is shown only after server confirmation.
static void drawWorking(const String& title, const String& detail) {
  using namespace UI;
  touchInvalidateContact();
  tft.fillScreen(BG);
  tft.fillRect(0, 0, W, 54, HEADER);
  uiText("InventorIt | Processing", W / 2, 27, W - 24, TFT_WHITE, HEADER);
  uiPanel(M, 76, W - 2 * M, 180, PANEL, ACCENT);
  uiText(title, W / 2, 124, W - 44, TEXT, PANEL, 4, 2);
  uiText(detail, W / 2, 177, W - 44, TEXT, PANEL, 2);
  uiText("Please wait for Firebase confirmation", W / 2, 218, W - 44, MUTED, PANEL, 2);
  tft.fillRect(0, FOOT, W, H - FOOT, HEADER);
  uiText("Processing...", W / 2, FOOT + 18, W - 24, TFT_WHITE, HEADER);
}

static void drawHeader(const char* title, int step = 0) {
  using namespace UI;
  tft.fillScreen(BG);
  tft.fillRect(0, 0, W, 54, HEADER);
  uiText(title, M, 17, step > 0 ? 358 : W - 2 * M,
         TFT_WHITE, HEADER, 4, 1, ML_DATUM);
  if (step > 0) {
    uiText(String(step) + "/5", W - M, 17, 80,
           TFT_WHITE, HEADER, 4, 1, MR_DATUM);
    for (int i = 0; i < 5; ++i) {
      tft.fillRect(i * 96, 51, 93, 3, i < step ? BLUE : BG);
    }
  } else {
    tft.drawFastHLine(0, 53, W, BORDER);
  }
  String detail = session.toolId;
  if (session.studentName.length()) {
    if (detail.length()) detail += "  |  ";
    detail += session.studentName;
  }
  if (!detail.length()) detail = "InventorIt | Attendance & Tool Logging";
  uiText(detail, M, 39, W - 2 * M, TFT_WHITE, HEADER, 2, 1, ML_DATUM);
}

static void uiCheck(int cx, int cy, uint16_t color) {
  for (int i = -1; i <= 1; ++i) {
    tft.drawLine(cx - 8, cy + i, cx - 2, cy + 6 + i, color);
    tft.drawLine(cx - 2, cy + 6 + i, cx + 10, cy - 7 + i, color);
  }
}

static void drawStartScreen() {
  using namespace UI;
  tft.fillScreen(BG);
  uiText("InventorIt", W / 2, 32, W - 24, CHARCOAL, BG, 4, 2);
  uiPanel(M, 68, W - 2 * M, 72, BG, BORDER);
  uiText("Tap card to Tap In / Tap Out", W / 2, 92, W - 44, TEXT, BG);
  uiText("Not checked in -> pick purpose | Checked in -> tap out", W / 2, 120, W - 44, MUTED, BG, 2);

  uiPanel(M, 152, 222, 118, PRIMARY, ACCENT);
  uiText("Borrow", 123, 184, 200, CHARCOAL, PRIMARY, 4, 2);
  uiText("Tools", 123, 222, 200, CHARCOAL, PRIMARY);
  uiText("Tap to borrow", 123, 252, 200, CHARCOAL, PRIMARY, 2);

  uiPanel(246, 152, 222, 118, BG, BORDER);
  uiText("Return", 357, 184, 200, CHARCOAL, BG, 4, 2);
  uiText("Tools", 357, 222, 200, CHARCOAL, BG);
  uiText("Tap to return", 357, 252, 200, MUTED, BG, 2);

  uiFooter("Tap RFID card or select a menu");
}

static void drawTapOutDoneScreen() {
  using namespace UI;
  tft.fillScreen(BG);
  tft.fillCircle(W / 2, 56, 34, SELECTED_BG);
  tft.drawCircle(W / 2, 56, 34, SELECTED);
  uiCheck(W / 2, 56, SELECTED);
  uiText("Tapped Out!", W / 2, 116, W - 24, CHARCOAL, BG, 4, 2);
  uiText(session.studentName, W / 2, 166, W - 24, TEXT, BG);
  uiText("NIM: " + session.nim + "  |  See you next time", W / 2, 206, W - 24, MUTED, BG, 2);
  uiFooter("Returning to home in 3s...");
}

static void drawBorrowTypeScreen() {
  using namespace UI;
  drawHeader("Borrow Tools");
  uiText("Choose equipment category first", W / 2, 92, W - 24, TEXT, BG);
  uiPanel(M, 125, 222, 142, PRIMARY, BORDER);
  uiText("Handheld", 123, 162, 200, CHARCOAL, PRIMARY);
  uiText("Tools", 123, 192, 200, CHARCOAL, PRIMARY);
  uiText("Tap to select", 123, 236, 200, CHARCOAL, PRIMARY, 2);

  uiPanel(246, 125, 222, 142, BG, BORDER);
  uiText("Large", 357, 162, 200, CHARCOAL, BG);
  uiText("Equipment", 357, 192, 200, CHARCOAL, BG);
  uiText("Tap to select", 357, 236, 200, CHARCOAL, BG, 2);
  uiFooter("Cancel");
}

static void drawBorrowCardWaitScreen() {
  using namespace UI;
  String modeLabel = (borrowTarget == BORROW_LARGE) ? "Borrow: Large Equipment" : "Borrow: Handheld Tools";
  drawHeader(modeLabel.c_str());
  uiPanel(M, 72, W - 2 * M, 198, BG, ACCENT);
  uiText("Tap Your Student Card", W / 2, 118, W - 44, CHARCOAL, BG, 4, 2);
  uiText("Unchecked-in -> purpose then scan", W / 2, 172, W - 44, TEXT, BG);
  uiText("Already checked-in -> straight to scan", W / 2, 214, W - 44, MUTED, BG, 2);
  uiFooter("Cancel");
}

static void drawCardTappedScreen() {
  using namespace UI;
  tft.fillScreen(BG);
  tft.fillCircle(W / 2, 46, 28, SELECTED_BG);
  tft.drawCircle(W / 2, 46, 28, SELECTED);
  uiCheck(W / 2, 46, SELECTED);
  uiText("Tapped In!", W / 2, 96, W - 24, CHARCOAL, BG, 4, 2);
  uiText(session.studentName, W / 2, 144, W - 24, TEXT, BG);
  uiText("NIM: " + session.nim, W / 2, 178, W - 24, MUTED, BG, 2);
  uiPanel(M, 198, W - 2 * M, 74, BG, BORDER);
  uiText("Attendance recorded", W / 2, 222, W - 44, TEXT, BG);
  uiText("Returning to home in 3s...", W / 2, 250, W - 44, MUTED, BG, 2);
  uiFooter("Auto-returning in 3s...");
}

static void drawScanWaitScreen() {
  using namespace UI;
  drawHeader("Scan equipment");
  uiPanel(M, 65, W - 2 * M, 209, PANEL, BORDER);
  const int bx = 164, by = 83, bw = 152, bh = 62;
  const int len = 16;
  for (int i = 0; i < 3; ++i) {
    tft.drawFastHLine(bx, by + i, len, ACCENT);
    tft.drawFastHLine(bx + bw - len, by + i, len, ACCENT);
    tft.drawFastHLine(bx, by + bh - 1 - i, len, ACCENT);
    tft.drawFastHLine(bx + bw - len, by + bh - 1 - i, len, ACCENT);
    tft.drawFastVLine(bx + i, by, len, ACCENT);
    tft.drawFastVLine(bx + bw - 1 - i, by, len, ACCENT);
    tft.drawFastVLine(bx + i, by + bh - len, len, ACCENT);
    tft.drawFastVLine(bx + bw - 1 - i, by + bh - len, len, ACCENT);
  }
  for (int i = 0, x = bx + 18; x < bx + bw - 17; ++i) {
    int bar = (i % 3 == 0) ? 5 : 2;
    tft.fillRect(x, by + 12, bar, bh - 24, TEXT);
    x += bar + 3;
  }
  uiText("Scan printer barcode", W / 2, 173, W - 44, TEXT, PANEL);
  uiText("Example: MK4001", W / 2, 210, W - 44, CHARCOAL, PANEL);
  uiText("Bluetooth scanner or manual entry", W / 2, 248, W - 44, MUTED, PANEL, 2);
  uiActions("Cancel", "Enter ID");
}

static void drawPurposeScreen() {
  using namespace UI;
  const bool printer = isPrinterPurpose();
  const char* const* purposes = printer ? UI_PRINTER_PURPOSES : UI_ATTENDANCE_PURPOSES;
  const int selectedPurpose = printer ? session.purposeIndex : attendancePurposeIndex;
  if (printer) drawHeader("Printer purpose", 1);
  else drawHeader(purposeForBorrowAfterCheckIn ? "Tap in before borrowing" : "Select visit purpose");
  for (int i = 0; i < 5; ++i) {
    const int y = 60 + i * 44;
    const bool selected = selectedPurpose == i + 1;
    const uint16_t bg = selected ? SELECTED_BG : PANEL;
    const uint16_t edge = selected ? SELECTED : BORDER;
    uiPanel(M, y, W - 2 * M, 40, bg, edge, 7);
    tft.fillRoundRect(M + 6, y + 5, 35, 30, 5, selected ? SELECTED_BG : PRIMARY);
    uiText(String(i + 1), M + 23, y + 20, 30, CHARCOAL,
           selected ? SELECTED_BG : PRIMARY);
    uiText(purposes[i], M + 53, y + 20, 365, TEXT, bg, 4, 1, ML_DATUM);
    if (selected) uiCheck(W - M - 19, y + 20, SELECTED);
  }
  uiFooter("Cancel");
}

static void drawMaterialScreen() {
  using namespace UI;
  drawHeader("Select filament", 2);
  for (int i = 0; i < MATERIAL_COUNT; ++i) {
    const int y = 64 + i * 72;
    const bool selected = session.material == PRINTER_MATERIALS[i];
    const uint16_t bg = selected ? SELECTED_BG : PANEL;
    uiPanel(M, y, W - 2 * M, 62, bg, selected ? SELECTED : BORDER);
    tft.fillRoundRect(M + 8, y + 8, 49, 46, 7, PRIMARY);
    uiText(String(i + 1), M + 32, y + 31, 43, CHARCOAL, PRIMARY);
    uiText(PRINTER_MATERIALS[i], W / 2, y + 31, 300, TEXT, bg, 4, 2);
    if (selected) uiCheck(W - M - 25, y + 31, SELECTED);
  }
  uiFooter("Cancel");
}

// Update only the numeric field inside the existing panel. Font 4 at
// size 3 fits the 80px high area; the +/- labels and borders stay intact.
static void drawDurationValue(bool minutes) {
  using namespace UI;
  const int cx = minutes ? 357 : 123;
  String value = minutes ? String(session.minutes) : String(session.hours);
  if (minutes && session.minutes < 10) value = "0" + value;
  tft.fillRect(cx - 100, 146, 200, 80, PANEL);
  uiText(value, cx, 186, 200, CHARCOAL, PANEL, 4, 3);
}

static void drawDurationScreen() {
  using namespace UI;
  drawHeader("Printing duration", 3);
  uiText("Filament: " + session.material, W / 2, 78, W - 24, MUTED, BG);
  uiPanel(M, 104, 222, 161, PANEL, ACCENT);
  uiPanel(246, 104, 222, 161, PANEL, ACCENT);
  uiText("+ HOURS", 123, 130, 200, MUTED, PANEL);
  uiText("+ MINUTES", 357, 130, 200, MUTED, PANEL);
  drawDurationValue(false);
  drawDurationValue(true);
  uiText("- HOURS", 123, 245, 200, TEXT, PANEL);
  uiText("- MINUTES", 357, 245, 200, TEXT, PANEL);
  uiActions("Cancel", "Next");
}

// Redraw only the weight value, leaving the keypad and panel untouched.
static void drawWeightValue() {
  using namespace UI;
  // Font 4 at size 2 fits this region without touching the grams label.
  tft.fillRect(22, 112, 176, 64, PANEL);
  uiText(weightInput.length() ? weightInput : "--", 110, 144,
         176, CHARCOAL, PANEL, 4, 2);
}

static void drawWeightScreen() {
  using namespace UI;
  drawHeader("Filament weight", 4);
  uiPanel(M, 62, 196, 212, PANEL, ACCENT);
  uiText("Weight", 110, 86, 176, MUTED, PANEL);
  drawWeightValue();
  uiText("grams", 110, 190, 176, TEXT, PANEL);
  uiText("Use keypad", 110, 230, 176, MUTED, PANEL, 2);
  uiText("C = clear", 110, 251, 176, MUTED, PANEL, 2);
  const char* keys[4][3] = {
    {"1", "2", "3"}, {"4", "5", "6"}, {"7", "8", "9"}, {"C", "0", "OK"}
  };
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 3; ++c) {
      int x = 218 + c * 85, y = 62 + r * 54;
      uint16_t bg = (r == 3 && c == 2) ? SELECTED_BG : PANEL;
      uint16_t edge = (r == 3 && c == 2) ? SELECTED : BORDER;
      uiPanel(x, y, 80, 50, bg, edge, 7);
      uiText(keys[r][c], x + 40, y + 25, 68,
             (r == 3 && c == 0) ? RED : TEXT, bg);
    }
  }
  uiFooter("Cancel");
}

static void uiSummaryRow(int y, const char* label, const String& value) {
  using namespace UI;
  uiPanel(M, y, W - 2 * M, 30, PANEL, PANEL, 4);
  uiText(label, M + 9, y + 15, 105, MUTED, PANEL, 2, 1, ML_DATUM);
  uiText(value, M + 120, y + 15, W - 2 * M - 132, TEXT, PANEL, 4, 1, ML_DATUM);
}

static void drawConfirmScreen() {
  using namespace UI;
  drawHeader("Review usage log", 5);
  uiPanel(M, 60, W - 2 * M, 46, PANEL, PANEL, 4);
  uiText("Printer", M + 9, 83, 105, MUTED, PANEL, 2, 1, ML_DATUM);
  uiText(session.toolId, M + 120, 73, 324, TEXT, PANEL, 4, 1, ML_DATUM);
  uiText(session.printerName, M + 120, 95, 324, MUTED, PANEL, 2, 1, ML_DATUM);
  String purpose = (session.purposeIndex >= 1 && session.purposeIndex <= 5)
                     ? String(UI_PRINTER_PURPOSES[session.purposeIndex - 1]) : "Unset";
  uiSummaryRow(109, "Purpose", purpose);
  uiSummaryRow(141, "Material", session.material);
  uiSummaryRow(173, "Duration", String(session.hours) + "h " + String(session.minutes) + "m");
  uiSummaryRow(205, "Weight", String(session.grams) + " g");
  uiPanel(M, 240, W - 2 * M, 38, PRIMARY, BORDER, 7);
  uiText("Submit usage log", W / 2, 259, W - 44, CHARCOAL, PRIMARY);
  uiFooter("Cancel");
}

static void drawDoneScreen() {
  using namespace UI;
  tft.fillScreen(BG);
  tft.fillCircle(W / 2, 51, 32, SELECTED_BG);
  tft.drawCircle(W / 2, 51, 32, SELECTED);
  uiCheck(W / 2, 51, SELECTED);
  uiText("Log saved!", W / 2, 107, W - 24, CHARCOAL, BG, 4, 2);
  uiText("Usage recorded successfully", W / 2, 150, W - 24, TEXT, BG);
  uiPanel(M, 173, W - 2 * M, 99, PANEL, BORDER);
  uiText(session.toolId + "  |  " + session.material, W / 2, 194, W - 44, TEXT, PANEL);
  uiText(String(session.grams) + " g  |  " + String(session.hours) + "h " +
         String(session.minutes) + "m", W / 2, 224, W - 44, CHARCOAL, PANEL);
  uiText(session.submittedAt, W / 2, 252, W - 44, MUTED, PANEL, 2);
  uiFooter("Returning to home...");
}

static void drawHandheldScan() {
  using namespace UI;
  drawHeader("Borrow handheld tools");
  uiPanel(M, 70, W - 2 * M, 204, BG, BLUE);
  for (int i = 0, x = 172; x < 309; ++i) {
    int w = i % 3 == 0 ? 5 : 2;
    tft.fillRect(x, 88, w, 47, CHARCOAL); x += w + 4;
  }
  tft.drawFastHLine(162, 112, 156, RED);
  uiText("Ready to scan", W / 2, 162, W - 44, CHARCOAL, BG, 4, 2);
  uiText("Scan as many tools as needed", W / 2, 211, W - 44, CHARCOAL, BG);
  uiText("Example: SLD001", W / 2, 249, W - 44, CHARCOAL, BG);
  uiActions("Cancel", "Enter ID");
}

static void drawHandheldList() {
  using namespace UI;
  drawHeader("Tools to borrow");
  const int pages = max(1, (toolCount + TOOLS_PER_PAGE - 1) / TOOLS_PER_PAGE);
  uiText(String(toolCount) + " queued / " + String(MAX_HANDHELD_TOOLS), M, 69, 280,
         CHARCOAL, BG, 4, 1, ML_DATUM);
  uiText(String(toolPage + 1) + "/" + String(pages), W - M, 69, 90,
         CHARCOAL, BG, 4, 1, MR_DATUM);
  if (!toolCount) {
    uiPanel(M, 86, W - 2 * M, 134, BG, BORDER);
    uiText("No tools scanned", W / 2, 130, W - 40, CHARCOAL, BG, 4, 2);
    uiText("Scan a tool to add it", W / 2, 185, W - 40, CHARCOAL, BG);
  }
  for (int row = 0; row < TOOLS_PER_PAGE; ++row) {
    int i = toolPage * TOOLS_PER_PAGE + row;
    if (i >= toolCount) break;
    const HandheldTool& item = toolQueue[i];
    const bool handover = item.status == "borrowed";
    int y = 85 + row * 36;
    uiPanel(M, y, W - 2 * M, 34, BG, BORDER, 6);
    tft.fillRoundRect(M + 3, y + 3, 28, 28, 4, BLUE);
    uiText(String(i + 1), M + 17, y + 17, 26, CHARCOAL, BLUE, 2);
    uiText(item.barcode, M + 38, y + 17, 103, CHARCOAL, BG, 4, 1, ML_DATUM);
    uiText(item.name, M + 150, y + 17, handover ? 190 : 280, CHARCOAL, BG, 4, 1, ML_DATUM);
    if (handover) {
      tft.fillRoundRect(360, y + 3, 104, 28, 4, YELLOW);
      uiText("TRANSFER", 412, y + 17, 100, CHARCOAL, YELLOW, 2);
    }
  }
  if (submittingTools || pendingBatchId.length()) {
    uiPanel(M, 234, W - 2 * M, 43, YELLOW, BORDER);
    uiText(submittingTools ? "Saving to Firebase..." : "Verify last submission", W / 2,
           255, W - 40, CHARCOAL, YELLOW);
    uiFooter(submittingTools ? "Do not disconnect" : "Tap yellow panel to verify");
  } else {
    uiPanel(M, 234, 140, 43, RED, BORDER);
    uiText("Cancel", 82, 255, 124, CHARCOAL, RED);
    uiPanel(162, 234, 144, 43, BG, BORDER);
    uiText("Prev  |  Next", 234, 255, 132, CHARCOAL, BG, 2);
    uint16_t submitFill = toolCount ? BLUE : BG;
    uiPanel(316, 234, 152, 43, submitFill, BORDER);
    uiText("Submit", 392, 255, 138, CHARCOAL, submitFill);
    uiActions("Tap row to remove", "Enter ID");
  }
}

static void drawHandheldDone() {
  using namespace UI;
  tft.fillScreen(BG);
  tft.fillCircle(W / 2, 56, 36, BLUE);
  uiCheck(W / 2, 56, CHARCOAL);
  uiText("Tools borrowed!", W / 2, 124, W - 24, CHARCOAL, BG, 4, 2);
  uiText(String(savedTools) + " tool(s) recorded", W / 2, 174, W - 24, CHARCOAL, BG);
  uiText("Thank you!", W / 2, 223, W - 24, CHARCOAL, BG, 4, 2);
  uiFooter("Returning to home...");
}

static void drawReturnScan() {
  using namespace UI;
  drawHeader("Return tools");
  uiPanel(M, 70, W - 2 * M, 204, BG, ACCENT);
  for (int i = 0, x = 172; x < 309; ++i) {
    int w = i % 3 == 0 ? 5 : 2;
    tft.fillRect(x, 88, w, 47, CHARCOAL); x += w + 4;
  }
  tft.drawFastHLine(162, 112, 156, RED);
  uiText("Ready to scan returns", W / 2, 162, W - 44, CHARCOAL, BG, 4, 2);
  uiText("Scan items to pile into return list", W / 2, 211, W - 44, CHARCOAL, BG);
  uiText("Example: SLD001", W / 2, 249, W - 44, MUTED, BG, 2);
  uiActions("Cancel", "Enter ID");
}

static void drawReturnList() {
  using namespace UI;
  drawHeader("Tools to return");
  const int pages = max(1, (toolCount + TOOLS_PER_PAGE - 1) / TOOLS_PER_PAGE);
  uiText(String(toolCount) + " queued / " + String(MAX_HANDHELD_TOOLS), M, 69, 280,
         CHARCOAL, BG, 4, 1, ML_DATUM);
  uiText(String(toolPage + 1) + "/" + String(pages), W - M, 69, 90,
         CHARCOAL, BG, 4, 1, MR_DATUM);
  if (!toolCount) {
    uiPanel(M, 86, W - 2 * M, 134, BG, BORDER);
    uiText("No return items scanned", W / 2, 130, W - 40, CHARCOAL, BG, 4, 2);
    uiText("Scan a borrowed tool to add it", W / 2, 185, W - 40, CHARCOAL, BG);
  }
  for (int row = 0; row < TOOLS_PER_PAGE; ++row) {
    int i = toolPage * TOOLS_PER_PAGE + row;
    if (i >= toolCount) break;
    const HandheldTool& item = toolQueue[i];
    int y = 85 + row * 36;
    uiPanel(M, y, W - 2 * M, 34, BG, BORDER, 6);
    tft.fillRoundRect(M + 3, y + 3, 28, 28, 4, BLUE);
    uiText(String(i + 1), M + 17, y + 17, 26, CHARCOAL, BLUE, 2);
    uiText(item.barcode, M + 38, y + 17, 103, CHARCOAL, BG, 4, 1, ML_DATUM);
    uiText(item.name, M + 150, y + 17, 190, CHARCOAL, BG, 4, 1, ML_DATUM);
    tft.fillRoundRect(352, y + 3, 112, 28, 4, YELLOW);
    uiText(item.borrowerID, 408, y + 17, 104, CHARCOAL, YELLOW, 2);
  }
  if (submittingTools || pendingBatchId.length()) {
    uiPanel(M, 234, W - 2 * M, 43, YELLOW, BORDER);
    uiText(submittingTools ? "Saving returns..." : "Return batch unconfirmed", W / 2,
           255, W - 40, CHARCOAL, YELLOW);
    uiFooter(submittingTools ? "Do not disconnect" : "Check DB; Serial: abandon");
  } else {
    uiPanel(M, 234, 140, 43, RED, BORDER);
    uiText("Cancel", 82, 255, 124, CHARCOAL, RED);
    uiPanel(162, 234, 144, 43, BG, BORDER);
    uiText("Prev  |  Next", 234, 255, 132, CHARCOAL, BG, 2);
    uint16_t submitFill = toolCount ? BLUE : BG;
    uiPanel(316, 234, 152, 43, submitFill, BORDER);
    uiText("Return All", 392, 255, 138, CHARCOAL, submitFill);
    uiActions("Tap row to remove", "Enter ID");
  }
}

static void drawReturnDone() {
  using namespace UI;
  tft.fillScreen(BG);
  tft.fillCircle(W / 2, 56, 36, BLUE);
  uiCheck(W / 2, 56, CHARCOAL);
  uiText("Tools returned!", W / 2, 124, W - 24, CHARCOAL, BG, 4, 2);
  uiText(String(savedTools) + " tool(s) marked available", W / 2, 174, W - 24, CHARCOAL, BG);
  uiText("Thank you!", W / 2, 223, W - 24, CHARCOAL, BG, 4, 2);
  uiFooter("Returning to home in 3s...");
}

static void renderCurrentState() {
  touchInvalidateContact();
  if (lastRenderedState != currentState) {
    // A scan-to-list transition is part of the same batch; don't discard
    // barcodes queued while the first item's lookup was still in progress.
    const bool sameBatch =
        (lastRenderedState == PT_HANDHELD_SCAN && currentState == PT_HANDHELD_LIST) ||
        (lastRenderedState == PT_RETURN_SCAN && currentState == PT_RETURN_LIST);
    if (!sameBatch) inputWindowStarted = millis();
    lastRenderedState = currentState;
  }
  if (keyboardOpen) { drawBarcodeKeyboard(); return; }
  switch (currentState) {
    case PT_START:            drawStartScreen(); break;
    case PT_TAPOUT_DONE:      drawTapOutDoneScreen(); break;
    case PT_BORROW_TYPE:      drawBorrowTypeScreen(); break;
    case PT_BORROW_CARD_WAIT: drawBorrowCardWaitScreen(); break;
    case PT_CARD_TAPPED:      drawCardTappedScreen(); break;
    case PT_LARGE_SCAN_WAIT:  drawScanWaitScreen(); break;
    case PT_PURPOSE:          drawPurposeScreen(); break;
    case PT_MATERIAL:         drawMaterialScreen(); break;
    case PT_DURATION:         drawDurationScreen(); break;
    case PT_WEIGHT:           drawWeightScreen(); break;
    case PT_CONFIRM:          drawConfirmScreen(); break;
    case PT_DONE:             drawDoneScreen(); break;
    case PT_HANDHELD_SCAN:    drawHandheldScan(); break;
    case PT_HANDHELD_LIST:    drawHandheldList(); break;
    case PT_HANDHELD_DONE:    drawHandheldDone(); break;
    case PT_RETURN_SCAN:      drawReturnScan(); break;
    case PT_RETURN_LIST:      drawReturnList(); break;
    case PT_RETURN_DONE:      drawReturnDone(); break;
  }
}

static void resetSession() {
  keyboardOpen = false;
  keyboardInput = "";
  weightInput = "";
  inputWindowStarted = millis();
  for (int i = 0; i < toolCount; ++i) toolQueue[i] = HandheldTool();
  toolCount = toolPage = savedTools = 0;
  cardVerified = submittingTools = false;
  purposeForBorrowAfterCheckIn = false;
  attendancePurposeIndex = 0;
  borrowTarget = BORROW_NONE;
  pendingBatchId = "";
  session.cardUid = "";
  session.nim = "";
  session.studentName = "";
  session.wasCheckedIn = false;
  session.toolId = "";
  session.printerName = "";
  session.purposeIndex = 0;
  session.material = "";
  session.hours = 0;
  session.minutes = 0;
  session.grams = 0;
  session.submittedAt = "";
  selectedMaterialIdx = 0;
  statusMsg = "";
}

static void goToBorrowScan() {
  if (borrowTarget == BORROW_LARGE) {
    currentState = PT_LARGE_SCAN_WAIT;
  } else {
    currentState = PT_HANDHELD_SCAN;
  }
}

static void printCommands() {
  Serial.println("\n=== InventorIt V9.3 Serial Commands ===");
  Serial.println("card:39958C06      -> Tap card on Home (not checked in -> purpose -> tap in; checked in -> tap out)");
  Serial.println("borrow             -> Open Borrow menu (choose small or large first)");
  Serial.println("return             -> Open Return Tools queue (scan items to pile up)");
  Serial.println("small / handheld   -> Select Handheld Tools");
  Serial.println("large              -> Select Large Equipment (3D printers)");
  Serial.println("scan:SLD001        -> Queue handheld borrow or return item");
  Serial.println("remove:SLD001      -> Remove queued tool");
  Serial.println("list / prev / next -> Queue list / pagination");
  Serial.println("submit             -> Commit handheld queue, return queue, or 3D printer log");
  Serial.println("abandon            -> Clear uncertain batch after manual DB check");
  Serial.println("scan:MK4001        -> Scan 3D printer");
  Serial.println("purpose:1..5       -> Select attendance or printer purpose on current screen");
  Serial.println("material:1..3      -> Select material (1=PLA, 2=PETG, 3=TPU)");
  Serial.println("dur:H,M            -> Set duration (e.g. dur:2,25)");
  Serial.println("grams:N            -> Set filament weight in grams (e.g. grams:45)");
  Serial.println("cancel             -> Return to start screen");
  Serial.println("calibrate / skipcal -> calibrate or skip touchscreen calibration");
  Serial.println("bt:retry           -> Reconnect Bluetooth scanner");
  Serial.println("rfid:retry         -> Restart PN532 initialization");
  Serial.println("rfid:status        -> PN532 firmware, cards, errors and heap");
  Serial.println("buzz               -> Test GPIO25 buzzer");
  Serial.println("db:status          -> C3 gateway, Firebase and heap status");
  Serial.println("db:card:<UID>      -> Read-only card and student lookup");
  Serial.println("db:keys:<UID>      -> Probe HEX and decimal keys (read only)");
  Serial.println("[RFID] Physical card taps accepted at Home / Borrow card prompt");
}

static bool inHandheld() {
  return currentState == PT_HANDHELD_SCAN || currentState == PT_HANDHELD_LIST;
}

static bool inReturnQueue() {
  return currentState == PT_RETURN_SCAN || currentState == PT_RETURN_LIST;
}

static void showError(const String& message) {
  statusMsg = message;
  Serial.println("[ERROR] " + message);
  renderCurrentState();
}

static int findQueued(const String& barcode) {
  for (int i = 0; i < toolCount; ++i) if (toolQueue[i].barcode == barcode) return i;
  return -1;
}

static void printToolQueue(const char* tag) {
  Serial.printf("[%s] %d / %d tools (not yet submitted)\n", tag, toolCount, MAX_HANDHELD_TOOLS);
  for (int i = 0; i < toolCount; ++i) {
    const HandheldTool& item = toolQueue[i];
    Serial.println(String(i + 1) + ". " + item.barcode + " - " + item.name);
    if (item.status == "borrowed") {
      Serial.println("    Borrower: " + item.borrowerName + " (" + item.borrowerID + ")");
    }
  }
  if (pendingBatchId.length()) Serial.println("[BATCH] Verify/Abandon: " + pendingBatchId);
}

static String newBatchId() {
  char buf[56];
  snprintf(buf, sizeof(buf), "B%010lu-%08lX%08lX", (unsigned long)time(nullptr),
           (unsigned long)esp_random(), (unsigned long)esp_random());
  return String(buf);
}

static void finishHandheld() {
  savedTools = toolCount;
  pendingBatchId = "";
  statusMsg = "";
  Serial.printf("[BATCH] Saved %d tool(s)\n", savedTools);
  currentState = PT_HANDHELD_DONE;
  doneShownAt = millis();
  renderCurrentState();
}

static void submitHandheld() {
  if (!toolCount) { showError("Scan at least one tool first"); return; }
  if (!isNetReady() || !Gateway_Ready()) { showError("Connect to Firebase first"); return; }
  if (pendingBatchId.length()) {
    String err;
    drawWorking("Verifying batch", "Checking previous submission; no duplicate write");
    if (FB_VerifyHandheld(pendingBatchId, err)) finishHandheld();
    else showError(err);
    return;
  }
  if (!cardVerified) { showError("Registered student card required"); return; }
  String batch = newBatchId(), err;
  submittingTools = true;
  currentState = PT_HANDHELD_LIST;
  renderCurrentState();
  HandheldCommitResult result = FB_CommitHandheld(toolQueue, toolCount, session.nim,
      session.studentName, batch, err);
  submittingTools = false;
  if (result == HC_SAVED) { finishHandheld(); return; }
  if (result == HC_UNCERTAIN) {
    pendingBatchId = batch;
    Serial.println("[BATCH] Uncertain result. submit = verify only. ID: " + batch);
    showError("Write unconfirmed; submit to verify");
  } else showError(err);
}

static void submitReturnQueue() {
  if (!toolCount) { showError("Scan at least one item to return"); return; }
  if (!isNetReady() || !Gateway_Ready()) { showError("Connect to Firebase first"); return; }
  if (pendingBatchId.length()) {
    showError("Unconfirmed return batch; use abandon after checking DB");
    return;
  }
  String batch = newBatchId(), err;
  submittingTools = true;
  currentState = PT_RETURN_LIST;
  renderCurrentState();
  HandheldCommitResult result = FB_CommitReturnHandheld(toolQueue, toolCount, batch, err);
  submittingTools = false;
  if (result == HC_SAVED) {
    savedTools = toolCount;
    pendingBatchId = "";
    statusMsg = "";
    Serial.printf("[RETURN BATCH] Returned %d tool(s)\n", savedTools);
    currentState = PT_RETURN_DONE;
    doneShownAt = millis();
    renderCurrentState();
    return;
  }
  if (result == HC_UNCERTAIN) {
    pendingBatchId = batch;
    Serial.println("[RETURN BATCH] Uncertain result. Check DB or abandon. ID: " + batch);
    showError("Return unconfirmed; check DB or abandon");
  } else {
    showError(err);
  }
}

static void handleHandheld(String cmd) {
  if (cmd.equalsIgnoreCase("list")) { printToolQueue("QUEUE"); }
  else if (cmd.equalsIgnoreCase("submit")) { submitHandheld(); return; }
  else if (cmd.equalsIgnoreCase("next")) {
    if ((toolPage + 1) * TOOLS_PER_PAGE < toolCount) ++toolPage;
  } else if (cmd.equalsIgnoreCase("prev")) {
    if (toolPage > 0) --toolPage;
  } else if (pendingBatchId.length()) {
    showError("Verify pending batch before editing"); return;
  } else if (cmd.startsWith("scan:")) {
    String code = cmd.substring(5); code.trim(); code.toUpperCase();
    if (findQueued(code) >= 0) { showError(code + ": already in list"); return; }
    if (toolCount >= MAX_HANDHELD_TOOLS) { showError("Queue full; submit or remove a tool"); return; }
    if (!isNetReady()) { showError("C3 gateway / Firebase required"); return; }
    drawWorking("Checking tool", code);
    HandheldTool item; String err;
    if (!FB_ReadHandheld(code, item, err)) { showError(err); return; }
    if (item.status == "borrowed" && item.borrowerID == session.nim) {
      showError(code + ": already borrowed by you"); return;
    }
    toolQueue[toolCount++] = item;
    toolPage = (toolCount - 1) / TOOLS_PER_PAGE;
    if (item.status == "borrowed") {
      Serial.println("[TRANSFER] On submit: return from " + item.borrowerName + ", borrow to " + session.studentName);
      statusMsg = "Transfer on submit: " + item.borrowerName;
    }
    printToolQueue("QUEUE");
  } else if (cmd.startsWith("remove:")) {
    String code = cmd.substring(7); code.trim(); code.toUpperCase();
    int i = findQueued(code);
    if (i < 0) { showError("Tool not in list"); return; }
    for (int j = i; j < toolCount - 1; ++j) toolQueue[j] = toolQueue[j + 1];
    toolQueue[--toolCount] = HandheldTool();
    toolPage = min(toolPage, max(0, (toolCount - 1) / TOOLS_PER_PAGE));
    printToolQueue("QUEUE");
  } else { showError("Use scan, remove, list, prev, next, submit"); return; }
  currentState = PT_HANDHELD_LIST;
  renderCurrentState();
}

static void handleReturnQueue(String cmd) {
  if (cmd.equalsIgnoreCase("list")) { printToolQueue("RETURN"); }
  else if (cmd.equalsIgnoreCase("submit")) { submitReturnQueue(); return; }
  else if (cmd.equalsIgnoreCase("next")) {
    if ((toolPage + 1) * TOOLS_PER_PAGE < toolCount) ++toolPage;
  } else if (cmd.equalsIgnoreCase("prev")) {
    if (toolPage > 0) --toolPage;
  } else if (pendingBatchId.length()) {
    showError("Resolve pending return batch first"); return;
  } else if (cmd.startsWith("scan:")) {
    String code = cmd.substring(5); code.trim(); code.toUpperCase();
    if (code.length() == 0) { showError("Empty item barcode"); return; }
    if (findQueued(code) >= 0) { showError(code + ": already in return list"); return; }
    if (toolCount >= MAX_HANDHELD_TOOLS) { showError("Return list full; submit or remove"); return; }
    if (!isNetReady()) { showError("C3 gateway / Firebase required"); return; }
    drawWorking("Checking tool", code);
    HandheldTool item; String err;
    if (!FB_ReadHandheld(code, item, err)) { showError(err); return; }
    if (item.status != "borrowed") { showError(code + ": is not currently borrowed"); return; }
    toolQueue[toolCount++] = item;
    toolPage = (toolCount - 1) / TOOLS_PER_PAGE;
    printToolQueue("RETURN");
  } else if (cmd.startsWith("remove:")) {
    String code = cmd.substring(7); code.trim(); code.toUpperCase();
    int i = findQueued(code);
    if (i < 0) { showError("Item not in return list"); return; }
    for (int j = i; j < toolCount - 1; ++j) toolQueue[j] = toolQueue[j + 1];
    toolQueue[--toolCount] = HandheldTool();
    toolPage = min(toolPage, max(0, (toolCount - 1) / TOOLS_PER_PAGE));
    printToolQueue("RETURN");
  } else { showError("Use scan, remove, list, prev, next, submit"); return; }
  currentState = PT_RETURN_LIST;
  renderCurrentState();
}

static bool lookupStudentByUid(const String& uid, String& outNim, String& outName, bool& outCheckedIn, bool& outVerified) {
  outNim = ""; outName = ""; outCheckedIn = false; outVerified = false;
  if (!isNetReady()) Gateway_Poll(true);
  if (!isNetReady()) return false;
  outNim = FB_GetNIM(uid);
  if (!outNim.length()) return false;
  if (!FB_GetStudent(outNim, outName, outCheckedIn)) return false;
  outVerified = true;
  return true;
}

static void handleCommand(String cmd) {
  cmd.trim();
  if (cmd.length() == 0) return;
  statusMsg = "";

  if (cmd.equalsIgnoreCase("help")) { printCommands(); return; }
  if (cmd.equalsIgnoreCase("db:status")) {
    Gateway_Poll(true);
    Serial.printf("[DB] gatewayReady=%d initialized=%d clientReady=%d heap=%u largest=%u\n",
                  Gateway_Ready(), firebaseInitialized, isNetReady() && Gateway_Ready(),
                  (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
    Serial.println("[DB] Client ready is not proof of database access; use db:card:<UID>");
    return;
  }
  if (cmd.startsWith("db:keys:")) {
    if (!isNetReady()) { Serial.println("[DB] C3 gateway/Firebase not ready"); return; }
    FB_DiagnoseCardKeys(cmd.substring(8));
    return;
  }
  if (cmd.startsWith("db:card:")) {
    String uid = cmd.substring(8), nim, name;
    bool checkedIn = false, verified = false;
    if (lookupStudentByUid(uid, nim, name, checkedIn, verified))
      Serial.printf("[DB] Read-only test OK; checkedIn=%d\n", checkedIn);
    else Serial.println("[DB] Test failed: " + (isNetReady() ? FB_LastStudentError() : String("C3 gateway/Firebase not ready")));
    return;
  }
  if (cmd.equalsIgnoreCase("calibrate") || cmd.equalsIgnoreCase("cal")) {
    keyboardOpen = false;
    touchStartCalibration(); return;
  }
  if (cmd.equalsIgnoreCase("skipcal")) {
    touchCancelCalibration(); renderCurrentState(); return;
  }
  if (touchCalibrating()) { touchCancelCalibration(); inputWindowStarted = millis(); renderCurrentState(); }
  if (keyboardOpen) { keyboardOpen = false; inputWindowStarted = millis(); renderCurrentState(); }
  if (cmd.equalsIgnoreCase("bt:retry")) {
    if (btWorker && btUsable.load()) { xTaskNotifyGive(btWorker); Serial.println("[BT] Reconnect requested"); }
    else Serial.println("[BT] Task unavailable; restart ESP32");
    return;
  }
  if (cmd.equalsIgnoreCase("rfid:status")) {
    Serial.printf("[RFID] ready=%d firmware=0x%08lX cards=%u errors=%u heap=%u\n",rfidReady.load(),(unsigned long)rfidFirmware.load(),rfidCards.load(),rfidErrors.load(),(unsigned)ESP.getFreeHeap());
    return;
  }
  if (cmd.equalsIgnoreCase("buzz")) { buzzerPulse(200); return; }
  if (cmd.equalsIgnoreCase("rfid:retry")) {
    if (rfidWorker) {
      xTaskNotifyGive(rfidWorker);
      Serial.println("[RFID] Restart requested");
    } else {
      Serial.println("[RFID] Task unavailable; restart ESP32");
    }
    return;
  }
  if (pendingBatchId.length() && cmd.equalsIgnoreCase("abandon")) {
    Serial.println("[BATCH] Manually abandoned: " + pendingBatchId + ". Check Firebase before rescanning.");
    resetSession(); currentState = PT_START; renderCurrentState(); return;
  }
  if (pendingBatchId.length() && (cmd.equalsIgnoreCase("cancel") || cmd.startsWith("card:") || cmd.equalsIgnoreCase("return"))) {
    showError("Unconfirmed batch: verify or manual abandon"); return;
  }
  if (inHandheld() && !cmd.equalsIgnoreCase("cancel")) { handleHandheld(cmd); return; }
  if (inReturnQueue() && !cmd.equalsIgnoreCase("cancel")) { handleReturnQueue(cmd); return; }

  if (currentState == PT_DONE || currentState == PT_HANDHELD_DONE ||
      currentState == PT_TAPOUT_DONE || currentState == PT_CARD_TAPPED || currentState == PT_RETURN_DONE) {
    if (!cmd.equalsIgnoreCase("cancel") && !cmd.startsWith("card:") &&
        !cmd.equalsIgnoreCase("borrow") && !cmd.equalsIgnoreCase("return")) return;
  }

  if (cmd.equalsIgnoreCase("cancel")) {
    resetSession();
    currentState = PT_START;
  } else if (cmd.equalsIgnoreCase("return")) {
    if (currentState != PT_START && currentState != PT_CARD_TAPPED &&
        currentState != PT_TAPOUT_DONE && currentState != PT_DONE &&
        currentState != PT_HANDHELD_DONE && currentState != PT_RETURN_DONE) {
      showError("Use cancel first to return tools"); return;
    }
    resetSession();
    currentState = PT_RETURN_SCAN;
  } else if (cmd.equalsIgnoreCase("borrow")) {
    if (currentState != PT_START && currentState != PT_CARD_TAPPED &&
        currentState != PT_TAPOUT_DONE && currentState != PT_DONE &&
        currentState != PT_HANDHELD_DONE && currentState != PT_RETURN_DONE) {
      showError("Use cancel first to start borrow"); return;
    }
    const bool reuseTapIn = currentState == PT_CARD_TAPPED && cardVerified && session.wasCheckedIn;
    BorrowTargetType savedTarget = BORROW_NONE;
    String savedUid = reuseTapIn ? session.cardUid : String();
    String savedNim = reuseTapIn ? session.nim : String();
    String savedName = reuseTapIn ? session.studentName : String();
    bool savedCheckedIn = reuseTapIn;
    bool savedVerified = reuseTapIn;
    resetSession();
    borrowTarget = savedTarget;
    session.cardUid = savedUid;
    session.nim = savedNim;
    session.studentName = savedName;
    session.wasCheckedIn = savedCheckedIn;
    cardVerified = savedVerified;
    currentState = PT_BORROW_TYPE;
  } else if (cmd.equalsIgnoreCase("small") || cmd.equalsIgnoreCase("handheld")) {
    if (currentState != PT_BORROW_TYPE && currentState != PT_CARD_TAPPED) {
      showError("Select 'borrow' first"); return;
    }
    borrowTarget = BORROW_HANDHELD;
    if (session.nim.length() > 0 && cardVerified) {
      if (session.wasCheckedIn) {
        goToBorrowScan();
      } else {
        purposeForBorrowAfterCheckIn = true;
        currentState = PT_PURPOSE;
      }
    } else {
      purposeForBorrowAfterCheckIn = true;
      currentState = PT_BORROW_CARD_WAIT;
    }
  } else if (cmd.equalsIgnoreCase("large")) {
    if (currentState != PT_BORROW_TYPE && currentState != PT_CARD_TAPPED) {
      showError("Select 'borrow' first"); return;
    }
    borrowTarget = BORROW_LARGE;
    if (session.nim.length() > 0 && cardVerified) {
      if (session.wasCheckedIn) {
        goToBorrowScan();
      } else {
        purposeForBorrowAfterCheckIn = true;
        currentState = PT_PURPOSE;
      }
    } else {
      purposeForBorrowAfterCheckIn = true;
      currentState = PT_BORROW_CARD_WAIT;
    }
  } else if (cmd.startsWith("card:")) {
    if (currentState != PT_START && currentState != PT_BORROW_CARD_WAIT &&
        currentState != PT_DONE && currentState != PT_HANDHELD_DONE &&
        currentState != PT_TAPOUT_DONE && currentState != PT_CARD_TAPPED && currentState != PT_RETURN_DONE) {
      showError("Finish or cancel current step first"); return;
    }

    bool wasWaitingBorrowCard = (currentState == PT_BORROW_CARD_WAIT);
    BorrowTargetType activeBorrowTarget = wasWaitingBorrowCard ? borrowTarget : BORROW_NONE;
    String uid = cmd.substring(5);
    uid.trim();
    uid.toUpperCase();

    resetSession();
    borrowTarget = activeBorrowTarget;
    session.cardUid = uid;

    String nim, name;
    bool checkedIn = false, verified = false;
    drawWorking("Reading student card", "Checking student and attendance status");
    if (!lookupStudentByUid(uid, nim, name, checkedIn, verified)) {
      String error = isNetReady() ? FB_LastStudentError() : String("C3 gateway/Firebase not ready");
      resetSession();
      borrowTarget = activeBorrowTarget;
      currentState = wasWaitingBorrowCard ? PT_BORROW_CARD_WAIT : PT_START;
      showError(error.length() ? error : String("Student lookup failed"));
      return;
    }

    session.nim = nim;
    session.studentName = name;
    session.wasCheckedIn = checkedIn;
    cardVerified = verified;

    if (!wasWaitingBorrowCard) {
      if (checkedIn) {
        drawWorking("Recording tap out", session.studentName);
        if (!isNetReady() || !FB_SetAttendance(nim, false, 0, "")) {
          String error = isNetReady() ? FB_LastStudentError() : String("C3 gateway/Firebase not ready");
          resetSession(); currentState = PT_START;
          showError(error); return;
        }
        session.wasCheckedIn = false;
        currentState = PT_TAPOUT_DONE;
        doneShownAt = millis();
      } else {
        purposeForBorrowAfterCheckIn = false;
        currentState = PT_PURPOSE;
      }
    } else {
      if (checkedIn) {
        goToBorrowScan();
      } else {
        purposeForBorrowAfterCheckIn = true;
        currentState = PT_PURPOSE;
      }
    }
  } else if (cmd.startsWith("scan:")) {
    if (currentState != PT_LARGE_SCAN_WAIT) { showError("Select borrow -> large first"); return; }
    String code = cmd.substring(5);
    code.trim();
    code.toUpperCase();
    if (code.length() == 0) {
      statusMsg = "Empty printer code";
      renderCurrentState();
      return;
    }
    drawWorking("Checking printer", code);
    session.toolId = code;
    session.purposeIndex = 0; // Printer purpose must be selected separately.
    session.printerName = getPrinterNameFromDbOrFallback(code);
    currentState = PT_PURPOSE;
  } else if (cmd.startsWith("purpose:")) {
    if (currentState != PT_PURPOSE) { showError("Follow the current screen"); return; }
    int p = cmd.substring(8).toInt();
    if (p < 1 || p > 5) {
      statusMsg = "Purpose must be 1..5";
      renderCurrentState();
      return;
    }
    if (isPrinterPurpose()) {
      session.purposeIndex = p;
      currentState = PT_MATERIAL;
    } else {
      attendancePurposeIndex = p;
      if (!isNetReady() || !cardVerified || !session.nim.length()) {
        showError("Verified card and Firebase required"); return;
      }
      drawWorking("Recording tap in", session.studentName);
      if (!FB_SetAttendance(session.nim, true, attendancePurposeIndex, getDateStr())) {
        showError(FB_LastStudentError()); return;
      }
      session.wasCheckedIn = true;

      if (purposeForBorrowAfterCheckIn && borrowTarget != BORROW_NONE) {
        purposeForBorrowAfterCheckIn = false;
        session.purposeIndex = 0;
        goToBorrowScan();
      } else {
        currentState = PT_CARD_TAPPED;
        doneShownAt = millis();
      }
    }
  } else if (cmd.startsWith("material:")) {
    if (currentState != PT_MATERIAL) { showError("Follow the current screen"); return; }
    String val = cmd.substring(9);
    val.trim();
    val.toUpperCase();
    int mIdx = -1;
    if (val == "1" || val == "PLA") mIdx = 0;
    else if (val == "2" || val == "PETG") mIdx = 1;
    else if (val == "3" || val == "TPU") mIdx = 2;

    if (mIdx < 0) {
      statusMsg = "Material must be 1..3 (PLA/PETG/TPU)";
      renderCurrentState();
      return;
    }
    selectedMaterialIdx = mIdx;
    session.material = PRINTER_MATERIALS[mIdx];
    currentState = PT_DURATION;
  } else if (cmd.startsWith("dur:")) {
    if (currentState != PT_DURATION) { showError("Follow the current screen"); return; }
    String args = cmd.substring(4);
    int comma = args.indexOf(',');
    if (comma < 0) {
      statusMsg = "Format: dur:H,M (e.g. dur:2,25)";
      renderCurrentState();
      return;
    }
    int h = args.substring(0, comma).toInt();
    int m = args.substring(comma + 1).toInt();
    if (h < 0 || h > (INT_MAX - 59) / 60 || m < 0 || m >= 60) {
      statusMsg = "Invalid hours or minutes";
      renderCurrentState();
      return;
    }
    session.hours = h;
    session.minutes = m;
    weightInput = "";
    currentState = PT_WEIGHT;
  } else if (cmd.startsWith("grams:")) {
    if (currentState != PT_WEIGHT) { showError("Follow the current screen"); return; }
    int g = cmd.substring(6).toInt();
    if (g <= 0) {
      statusMsg = "Enter weight > 0";
      uiFooter("Cancel");
      return;
    }
    session.grams = g;
    currentState = PT_CONFIRM;
  } else if (cmd.equalsIgnoreCase("submit")) {
    if (currentState != PT_CONFIRM || session.toolId.length() == 0 || session.purposeIndex < 1 || session.material.length() == 0 || session.grams <= 0) {
      statusMsg = "Set printer, purpose, and material first";
      renderCurrentState();
      return;
    }
    session.submittedAt = getSubmitTimestampStr();
    String err = "";
    drawWorking("Saving printer usage", session.toolId);
    if (pushLogToRealtimeDb(session, err)) {
      currentState = PT_DONE;
      doneShownAt = millis();
    } else {
      statusMsg = "DB Error: " + err;
      currentState = PT_CONFIRM;
    }
  } else {
    statusMsg = "Unknown command: " + cmd;
  }

  renderCurrentState();
}


// ============================================================================
// PN532: sole owner of Wire. Adafruit initialization matches the known standalone
// sketch; checked I2C frames for scans distinguish empty field from bus failures.
static void rfidTask(void*) {
  Adafruit_PN532 nfc(PN532_IRQ, PN532_RESET, &Wire);
  Pn532Bus bus(Wire);
  bool wireStarted=false, ready=false;
  char heldUid[21]={};
  uint32_t lastEventAt=0, absentSince=0;
  unsigned absentReads=0, failures=0;
  bool hadEvent=false;
  for (;;) {
    if(!ready) {
      rfidReady.store(false);
      rfidFirmware.store(0);
      if(wireStarted){bus.abortCommand();Wire.end();wireStarted=false;}
      Serial.printf("[RFID] Init I2C SDA%d SCL%d, heap=%u\n",PN532_SDA,PN532_SCL,(unsigned)ESP.getFreeHeap());
      wireStarted=Wire.begin(PN532_SDA,PN532_SCL,PN532_I2C_FREQ);
      if(wireStarted)Wire.setTimeOut(100);
      bool begun=wireStarted && nfc.begin();
      uint32_t fw=begun?nfc.getFirmwareVersion():0;
      bool sam=fw && ((fw>>24)&0xFF)==0x32 && nfc.SAMConfig();
      if(sam && bus.configure()) {
        rfidFirmware.store(fw);rfidReady.store(true);ready=true;
        failures=0;absentReads=0;
        Serial.printf("[RFID] Found PN5%02X firmware %u.%u; ready\n",(unsigned)((fw>>24)&255),(unsigned)((fw>>16)&255),(unsigned)((fw>>8)&255));
      } else {
        ++rfidErrors;
        Serial.printf("[RFID] Init failed: Wire=%d begin=%d firmware=0x%08lX SAM=%d cfg=%s SDA=%d SCL=%d\n",wireStarted,begun,(unsigned long)fw,sam,bus.error(),digitalRead(PN532_SDA),digitalRead(PN532_SCL));
        Serial.println("[RFID] Retrying in 5 seconds; rfid:retry retries now.");
      }
      rfidFirstAttemptDone.store(true);
      if(!ready){ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(5000));continue;}
    }
    if(ulTaskNotifyTake(pdTRUE,0)){ready=false;continue;}
    uint8_t uid[10]={};uint8_t length=0;
    Pn532Bus::Result result=bus.scan(uid,length);
    uint32_t now=millis();
    if(result==Pn532Bus::ERROR){
      ++rfidErrors;absentReads=0;
      Serial.printf("[RFID] Scan failed: %s; SDA=%d SCL=%d\n",bus.error(),digitalRead(PN532_SDA),digitalRead(PN532_SCL));
      bus.abortCommand();
      if(++failures>=3){ready=false;rfidReady.store(false);ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(2000));}
    } else if(result==Pn532Bus::EMPTY){
      failures=0;
      if(!absentReads)absentSince=now;
      if(absentReads<1000)++absentReads;
      if(absentReads>=3&&now-absentSince>=PN532_ABSENCE_MS)heldUid[0]='\0';
    } else {
      failures=0;absentReads=0;
      RfidEvent event{};const char* hex="0123456789ABCDEF";
      for(uint8_t i=0;i<length;++i){event.uid[2*i]=hex[uid[i]>>4];event.uid[2*i+1]=hex[uid[i]&15];}
      event.detectedAt=now;
      if(strcmp(event.uid,heldUid)!=0&&(!hadEvent||now-lastEventAt>=PN532_CARD_INTERVAL_MS)){
        strcpy(heldUid,event.uid);lastEventAt=now;hadEvent=true;++rfidCards;
        Serial.printf("[RFID] UID: %s (%u bytes)\n",event.uid,(unsigned)length);
        buzzerPulse(100); // Confirms hardware read even if UI ignores it.
        if(xQueueSend(rfidEvents,&event,0)!=pdTRUE)Serial.println("[RFID] Queue full; re-tap");
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

static void initRfid() {
  rfidEvents = xQueueCreate(4, sizeof(RfidEvent));
  if (!rfidEvents) {
    Serial.println("[RFID] Queue allocation failed; Serial still enabled.");
    return;
  }
  if (xTaskCreate(rfidTask, "PN532", 6144, nullptr, 1, &rfidWorker) != pdPASS) {
    vQueueDelete(rfidEvents);
    rfidEvents = nullptr;
    rfidWorker = nullptr;
    Serial.println("[RFID] Task allocation failed; Serial still enabled.");
  }
}

static void serviceRfid() {
  if (!rfidEvents) return;
  RfidEvent event;
  while (xQueueReceive(rfidEvents, &event, 0) == pdTRUE) {
    // Never let an old queued tap change a later session after a slow DB call.
    if (keyboardOpen || int32_t(event.detectedAt-inputWindowStarted)<0 || millis() - event.detectedAt > 1500 ||
        (currentState != PT_START && currentState != PT_BORROW_CARD_WAIT) ||
        pendingBatchId.length()) {
      Serial.println("[RFID] Tap ignored; wait for card prompt and re-tap.");
      continue;
    }
    // Exact same UID format and workflow as manually entering card:<UID>.
    handleCommand(String("card:") + event.uid);
  }
}


// Bluetooth task owns SPP only. Main loop owns all UI/DB operations.
static void scannerTask(void*) {
    if (!bt.begin("InventorIt", true)) {
        Serial.println("[BT] begin failed; Serial remains usable");
        vTaskDelete(nullptr);
        return;
    }

    // Remove previous scanner pairing
    bool removed = bt.unpairDevice(scannerMAC);

    Serial.printf("[BT] Unpair request: %s\n",
                  removed ? "OK" : "FAILED");

    delay(1000);

    btUsable.store(true);
  char code[65]={}; unsigned n=0; bool overflow=false;
  bool wasConnected=false, first=true; uint32_t lastAttempt=0,lastByte=0;
  auto reset=[&](){n=0;overflow=false;};
  auto finish=[&](){
    if(overflow){Serial.println("[BT] Invalid/oversize barcode discarded");reset();return;}
    if(!n)return;
    BarcodeEvent e{}; memcpy(e.code,code,n); e.code[n]=0; e.at=millis();
    if(xQueueSend(btEvents,&e,0)!=pdTRUE)Serial.println("[BT] Queue full; rescan");
    reset();
  };
  for(;;){
    bool manual=ulTaskNotifyTake(pdTRUE,0)>0;
    if(manual&&bt.connected()){bt.disconnect();reset();wasConnected=false;vTaskDelay(pdMS_TO_TICKS(250));}
    if(!bt.connected()){
      if(wasConnected){reset();wasConnected=false;Serial.println("[BT] Disconnected");}
      if(first||manual||millis()-lastAttempt>=8000){
        first=false;Serial.println("[BT] Connecting to scanner...");
        bool ok=bt.connect(scannerMAC); lastAttempt=millis();
        Serial.println(ok?"[BT] Connected":"[BT] Connect failed; will retry");
      }
    }
    if(bt.connected()){
      wasConnected=true;
      for(int i=0;i<256&&bt.available();++i){
        int c=bt.read(); if(c<0)break;
        if(c=='\r'||c=='\n'){finish();continue;}
        lastByte=millis();
        if(c<32||c>126||n>=64)overflow=true;
        else if(!overflow)code[n++]=char(c);
      }
      if((n||overflow)&&!bt.available()&&millis()-lastByte>=200)finish();
    }
    vTaskDelay(pdMS_TO_TICKS(15));
  }
}
static void initScanner(){
  btEvents=xQueueCreate(8,sizeof(BarcodeEvent));
  if(!btEvents){Serial.println("[BT] Queue allocation failed");return;}
  if(xTaskCreate(scannerTask,"scanner",6144,nullptr,1,&btWorker)!=pdPASS){
    vQueueDelete(btEvents);btEvents=nullptr;btWorker=nullptr;Serial.println("[BT] Task allocation failed");
  }
}
static void serviceScanner(){
  if(!btEvents)return;
  BarcodeEvent e;
  while(xQueueReceive(btEvents,&e,0)==pdTRUE){
    // Retain queued scans only inside the active borrow/return batch.
    // State changes, cancel, and manual input still invalidate older events.
    const uint32_t maxAge = (inHandheld() || inReturnQueue()) ? 30000u : 1500u;
    if(keyboardOpen||int32_t(e.at-inputWindowStarted)<0||millis()-e.at>maxAge||pendingBatchId.length()||
       !(inHandheld()||inReturnQueue()||currentState==PT_LARGE_SCAN_WAIT)){
      Serial.println("[BT] Scan ignored; rescan at equipment prompt");continue;
    }
    String code(e.code);code.trim();code.toUpperCase();
    // Never treat a scanner payload as a privileged Serial command or DB path.
    bool valid=code.length()>0;
    for(unsigned i=0;i<code.length();++i){char c=code[i];if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'))valid=false;}
    if(!valid){Serial.println("[BT] Invalid equipment barcode");continue;}
    Serial.println("[BT] Scan: "+code);
    buzzerPulse(70);
    handleCommand(String("scan:")+code);
  }
}

// Touch UI -- the application state machine is shared by Serial, RFID and touch.
static bool hit(int x,int y,int l,int t,int w,int h) {
  return x>=l && x<l+w && y>=t && y<t+h;
}
static const char KEY_ROWS[4][11] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM_"};
static void drawKeyboardValue() {
  tft.fillRect(12,61,456,41,UI::BG);
  uiText(keyboardInput.length()?keyboardInput:"Enter equipment ID",240,81,448,UI::TEXT,UI::BG,4);
}
static void drawBarcodeKeyboard() {
  using namespace UI;
  drawHeader("Manual equipment ID");
  drawKeyboardValue();
  for (int r=0;r<4;r++) for(int c=0;c<10 && KEY_ROWS[r][c];c++) {
    int l=10+c*46, t=106+r*40;
    uiPanel(l,t,44,38,BG,BORDER,4);
    uiText(String(KEY_ROWS[r][c]),l+22,t+19,40,TEXT,BG,4);
  }
  uiPanel(10,274,110,38,RED,BORDER,4); uiText("Cancel",65,293,105,TEXT,RED,2);
  uiPanel(126,274,110,38,BG,BORDER,4); uiText("Clear",181,293,105,TEXT,BG,2);
  uiPanel(242,274,110,38,BG,BORDER,4); uiText("Backspace",297,293,105,TEXT,BG,2);
  uiPanel(358,274,112,38,BLUE,BORDER,4); uiText("OK",414,293,105,TEXT,BLUE,4);
}
static void openKeyboard() {
  if (pendingBatchId.length() || submittingTools) return;
  keyboardInput=""; keyboardOpen=true; inputWindowStarted=millis(); renderCurrentState();
}
static void handleTouch(int x,int y) {
  if (keyboardOpen) {
    for (int r=0;r<4;r++) for(int c=0;c<10 && KEY_ROWS[r][c];c++)
      if(hit(x,y,10+c*46,106+r*40,44,38)) {
        if(keyboardInput.length()<64) keyboardInput+=KEY_ROWS[r][c];
        drawKeyboardValue(); return;
      }
    if(y>=274 && y<312) {
      if(x>=10 && x<120) {keyboardOpen=false;inputWindowStarted=millis();renderCurrentState();}
      else if(x>=126 && x<236) {keyboardInput="";drawKeyboardValue();}
      else if(x>=242 && x<352) {if(keyboardInput.length())keyboardInput.remove(keyboardInput.length()-1);drawKeyboardValue();}
      else if(x>=358 && x<470 && keyboardInput.length()) {
        String code=keyboardInput; keyboardOpen=false; inputWindowStarted=millis();
        handleCommand("scan:"+code);
      }
    }
    return;
  }
  if (statusMsg.length() && y >= UI::FOOT && y < UI::FOOT + 17 &&
      (currentState == PT_LARGE_SCAN_WAIT || currentState == PT_HANDHELD_SCAN ||
       currentState == PT_RETURN_SCAN || currentState == PT_HANDHELD_LIST ||
       currentState == PT_RETURN_LIST || currentState == PT_DURATION)) return;
  switch(currentState) {
    case PT_START:
      if(hit(x,y,12,152,222,118))handleCommand("borrow");
      else if(hit(x,y,246,152,222,118))handleCommand("return");
      break;
    case PT_BORROW_TYPE:
      if(hit(x,y,12,125,222,142))handleCommand("small");
      else if(hit(x,y,246,125,222,142))handleCommand("large");
      else if(y>=284)handleCommand("cancel");
      break;
    case PT_BORROW_CARD_WAIT:
      if(y>=284)handleCommand("cancel"); break;
    case PT_LARGE_SCAN_WAIT: case PT_HANDHELD_SCAN: case PT_RETURN_SCAN:
      if(y>=284){if(x<240)handleCommand("cancel");else openKeyboard();} break;
    case PT_HANDHELD_LIST: case PT_RETURN_LIST:
      if(submittingTools)break;
      if(pendingBatchId.length()) {
        if(currentState==PT_HANDHELD_LIST&&hit(x,y,12,234,456,43))handleCommand("submit");
        break;
      }
      if(hit(x,y,12,234,140,43))handleCommand("cancel");
      else if(hit(x,y,162,234,72,43))handleCommand("prev");
      else if(hit(x,y,234,234,72,43))handleCommand("next");
      else if(hit(x,y,316,234,152,43))handleCommand("submit");
      else if(y>=284&&x>=240)openKeyboard();
      else for(int r=0;r<TOOLS_PER_PAGE;r++) {
        int i=toolPage*TOOLS_PER_PAGE+r;
        if(i<toolCount&&hit(x,y,12,85+r*36,456,34)){handleCommand("remove:"+toolQueue[i].barcode);return;}
      }
      break;
    case PT_PURPOSE:
      for(int i=0;i<5;i++)if(hit(x,y,12,60+i*44,456,40)){handleCommand("purpose:"+String(i+1));return;}
      if(y>=284)handleCommand("cancel");break;
    case PT_MATERIAL:
      for(int i=0;i<3;i++)if(hit(x,y,12,64+i*72,456,62)){handleCommand("material:"+String(i+1));return;}
      if(y>=284)handleCommand("cancel");break;
    case PT_DURATION:
      if(y>=284){if(x<240)handleCommand("cancel");else handleCommand("dur:"+String(session.hours)+","+String(session.minutes));return;}
      for(int i=0;i<2;i++) {
        int l=12+i*234; int &v=i?session.minutes:session.hours; int limit=i?59:999;
        if(hit(x,y,l,104,222,53)) {
          const int next = min(limit,v+1);
          if(next != v) { v = next; drawDurationValue(i == 1); }
          return;
        }
        if(hit(x,y,l,222,222,43)) {
          const int next = max(0,v-1);
          if(next != v) { v = next; drawDurationValue(i == 1); }
          return;
        }
      }
      break;
    case PT_WEIGHT:
      if(y>=284){handleCommand("cancel");break;}
      for(int r=0;r<4;r++)for(int c=0;c<3;c++)if(hit(x,y,218+c*85,62+r*54,80,50)) {
        int k=r*3+c;
        if(k==11){handleCommand("grams:"+weightInput);return;}
        bool changed = false;
        if(k==9) {
          changed = weightInput.length() > 0;
          weightInput = "";
        } else if(weightInput.length()<6) {
          weightInput += String(k==10?0:k+1);
          changed = true;
        }
        if(changed) {
          drawWeightValue();
          // Clear the validation notice only after the user enters a valid weight.
          if(statusMsg == "Enter weight > 0" && weightInput.toInt() > 0) {
            statusMsg = "";
            uiFooter("Cancel");
          }
        }
        return;
      }
      break;
    case PT_CONFIRM:
      if(hit(x,y,12,240,456,38))handleCommand("submit");else if(y>=284)handleCommand("cancel");break;
    default: break; // Success screens return automatically, as in V5.
  }
}
static void pollSerial() {
  static String line; static bool overflow=false;
  while(Serial.available()) {
    int c=Serial.read();
    if(c=='\r'||c=='\n') {
      if(overflow)Serial.println("[SERIAL] Line too long");
      else if(line.length())handleCommand(line);
      line="";overflow=false;
    } else if(c>=32&&c<=126) {
      if(!overflow&&line.length()<160)line+=char(c);else overflow=true;
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);

  buzzerBegin();
  touchBegin(tft); // Configure separate MISO and touch CS/IRQ before LCD init.
  tft.init();
  tft.setRotation(3);

  resetSession();
  currentState = PT_START;
  renderCurrentState();

  // Preserve CleanBuild startup: NFC before Classic BT. Wi-Fi runs only on C3.
  initRfid();
  uint32_t rfidBoot=millis();
  while(rfidWorker && !rfidFirstAttemptDone.load() && millis()-rfidBoot<8000)delay(20);
  Gateway_Init();
  firebaseInitialized = true; // UART initialized; C3 network readiness checked independently.
  Serial.println("[BOOT] C3 UART gateway; main ESP32 Wi-Fi/TLS disabled");

  printCommands();
  if(rfidEvents)xQueueReset(rfidEvents);
  inputWindowStarted=millis();
  initScanner();
  if(!touchCalibrated())touchStartCalibration();
}

void loop() {
  Gateway_Poll();

  pollSerial();
  if(touchCalibrating()) {
    if(rfidEvents)xQueueReset(rfidEvents);
    if(btEvents)xQueueReset(btEvents);
    if(touchCalibrationTick()) {inputWindowStarted=millis();renderCurrentState();}
    delay(10);return;
  }
  int x,y;
  if(touchTap(x,y)){buzzerPulse(35);handleTouch(x,y);}
  serviceRfid();
  serviceScanner();
  delay(1);

  if ((currentState == PT_CARD_TAPPED || currentState == PT_TAPOUT_DONE || currentState == PT_RETURN_DONE) &&
      millis() - doneShownAt >= TAP_STATUS_DURATION_MS) {
    resetSession();
    currentState = PT_START;
    renderCurrentState();
  } else if ((currentState == PT_DONE || currentState == PT_HANDHELD_DONE) &&
             millis() - doneShownAt >= DONE_SCREEN_DURATION_MS) {
    resetSession();
    currentState = PT_START;
    renderCurrentState();
  }
}