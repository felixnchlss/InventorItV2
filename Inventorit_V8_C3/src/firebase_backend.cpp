// ===============================================================================================
// firebase.cpp - FIREBASE DATABASE IMPLEMENTATION
// Implements all database operations: authentication, student lookup, attendance, borrowing
// ===============================================================================================

#include "firebase_backend.h"
#include <esp_system.h>
#include <stdio.h>
#include <time.h>

// ===============================================================================================
// SECTION 1: FIREBASE CREDENTIALS & CONFIGURATION
// Controls: Database connection, security, host address
// ===============================================================================================

// Firebase credentials stay on the C3 gateway.
FirebaseData fbdo;
LiteFirebase Firebase;

void Firebase_Init() {
  // Wi-Fi and TLS are initialized in gateway main.cpp.
  Serial.printf("[DB] C3 REST backend configured; heap=%u\n", (unsigned)ESP.getFreeHeap());
}

// ===============================================================================================
// SECTION 4: STUDENT LOOKUP FUNCTIONS
// Controls: Card UID to NIM conversion, student data retrieval
// ===============================================================================================
// Read only specific keys; never download the whole users/card registry.
static String lastStudentError;
String FB_LastStudentError() { return lastStudentError; }

static bool studentError(const String& message) {
  lastStudentError = message;
  Serial.println("[DB] " + message);
  return false;
}

static bool studentReady() {
  if (Firebase.ready()) return true;
  return studentError("Firebase client not ready");
}

static bool studentReadError(const char* stage) {
  int code = fbdo.httpCode();
  Serial.printf("[DB] %s failed: HTTP=%d reason=%s heap=%u\n", stage, code,
                fbdo.errorReason().c_str(), (unsigned)ESP.getFreeHeap());
  return studentError(String(stage) + " failed (" + String(code) + ")");
}

static bool validNim(const String& value) {
  if (!value.length() || value.length() > 64) return false;
  for (unsigned i = 0; i < value.length(); ++i) {
    char c = value[i];
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
          (c >= 'a' && c <= 'z') || c == '_' || c == '-')) return false;
  }
  return true;
}

// Set to 1 ONLY if the database stores the 4-byte UID as a big-endian
// decimal number (the format printed by the standalone PN532 example).
// Default is the original InventorIt hexadecimal format. Never auto-switch
// identity formats: another card could have a matching key.
#ifndef FB_CARD_KEY_DECIMAL
#define FB_CARD_KEY_DECIMAL 0
#endif
#if FB_CARD_KEY_DECIMAL != 0 && FB_CARD_KEY_DECIMAL != 1
#error FB_CARD_KEY_DECIMAL must be 0 or 1
#endif

static bool normalizeHexUid(String& uid) {
  uid.trim(); uid.toUpperCase();
  if (uid.length() != 8 && uid.length() != 14 && uid.length() != 20) return false;
  for (unsigned i = 0; i < uid.length(); ++i) {
    char c = uid[i];
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
  }
  return true;
}

static String decimalUid(const String& uid) {
  if (uid.length() != 8) return "";
  uint32_t result = 0;
  for (unsigned i = 0; i < uid.length(); ++i) {
    char c = uid[i];
    result = (result << 4) | (uint32_t)(c <= '9' ? c - '0' : c - 'A' + 10);
  }
  return String((unsigned long)result);
}

static bool digitsOnly(const String& value) {
  if (!value.length()) return false;
  for (unsigned i = 0; i < value.length(); ++i)
    if (value[i] < '0' || value[i] > '9') return false;
  return true;
}

String FB_GetNIM(String uid) {
  lastStudentError = "";
  if (!normalizeHexUid(uid)) { studentError("Invalid card UID"); return ""; }
  if (!studentReady()) return "";

#if FB_CARD_KEY_DECIMAL
  String key = decimalUid(uid);
  if (!key.length()) { studentError("Decimal mode needs 4-byte UID"); return ""; }
  String lower = key;
#else
  String key = uid;
  String lower = uid; lower.toLowerCase();
#endif
  // Only try lowercase after a confirmed absent uppercase path.
  for (int attempt = 0; attempt < (lower == key ? 1 : 2); ++attempt) {
    String path = "/cardIDtostudentNo/" + (attempt == 0 ? key : lower);
    Serial.println("[DB] GET " + path);
    bool ok = Firebase.RTDB.get(&fbdo, path.c_str());
    int code = fbdo.httpCode();
    String type = fbdo.dataType();
    Serial.printf("[DB] mapping ok=%d HTTP=%d type=%s\n", ok, code, type.c_str());
    if (code == FIREBASE_ERROR_PATH_NOT_EXIST || (ok && code == 200 && type == "null")) continue;
    if (!ok) { studentReadError("Card lookup"); return ""; }
    String nim;
    if (type == "string") nim = fbdo.stringData();
    else if (type == "int" || type == "integer" || type == "double" || type == "float") {
      // Raw JSON number preserves all digits, including NIMs > INT32_MAX.
      nim = fbdo.payload(); nim.trim();
      if (!digitsOnly(nim)) { studentError("NIM must be integer or string"); return ""; }
    } else { studentError("Unsupported card mapping type: " + type); return ""; }
    nim.trim();
    if (!validNim(nim)) { studentError("Invalid student number in card mapping"); return ""; }
    Serial.println("[DB] Card mapping found");
    return nim;
  }
  studentError("Card UID not registered");
  return "";
}

// Read-only probe. Does not select a student, change the key mode, or write data.
// Do not use these alternate keys to authenticate automatically.
void FB_DiagnoseCardKeys(String uid) {
  if (!normalizeHexUid(uid)) { Serial.println("[DB] Invalid hex UID (8, 14 or 20 digits)"); return; }
  if (!studentReady()) return;
  String lower = uid; lower.toLowerCase();
  String keys[3] = {uid, lower, decimalUid(uid)};
  const char* formats[3] = {"HEX uppercase", "HEX lowercase", "DECIMAL big-endian"};
  Serial.printf("[DB] Configured UID mode: %s\n", FB_CARD_KEY_DECIMAL ? "DECIMAL" : "HEX");
  for (int i = 0; i < 3; ++i) {
    if (!keys[i].length() || (i == 1 && keys[1] == keys[0]) ||
        (i == 2 && (keys[2] == keys[0] || keys[2] == keys[1]))) continue;
    String path = "/cardIDtostudentNo/" + keys[i];
    bool ok = Firebase.RTDB.get(&fbdo, path.c_str());
    int code = fbdo.httpCode();
    String type = fbdo.dataType();
    bool absent = code == FIREBASE_ERROR_PATH_NOT_EXIST || (ok && code == 200 && type == "null");
    Serial.printf("[DB] %s %s -> %s HTTP=%d type=%s\n", formats[i], path.c_str(),
                  absent ? "MISSING" : ok ? "FOUND" : "READ FAILED", code, type.c_str());
    if (!ok && !absent) Serial.println("[DB] reason=" + fbdo.errorReason());
  }
  Serial.println("[DB] Diagnostic only; verify the exact card mapping in Firebase before changing UID mode.");
}

bool FB_GetStudent(String nim, String &name, bool &isCheckedIn) {
  lastStudentError = "";
  name = "";
  if (!validNim(nim)) return studentError("Invalid student number");
  if (!studentReady()) return false;
  String base = "/users/" + nim;
  if (!Firebase.RTDB.get(&fbdo, (base + "/studentName").c_str())) return studentReadError("Student name read");
  if (fbdo.dataType() != "string") return studentError("Student name missing or not string");
  String foundName = fbdo.stringData(); foundName.trim();
  if (!foundName.length()) return studentError("Student name empty");
  if (!Firebase.RTDB.get(&fbdo, (base + "/isStudentCheckedIn").c_str())) return studentReadError("Attendance read");
  String type = fbdo.dataType();
  if (type != "boolean" && type != "bool") return studentError("Attendance field missing or not boolean");
  isCheckedIn = fbdo.boolData();
  name = foundName;
  Serial.printf("[DB] Student verified; checkedIn=%d\n", isCheckedIn);
  return true;
}

// Commit attendance status and history together; report success only on ACK.
bool FB_SetAttendance(String nim, bool isCheckIn, int purpose, String dateStr) {
  lastStudentError = "";
  if (!validNim(nim)) return studentError("Invalid student number");
  if (!studentReady()) return false;
  if (isCheckIn && (purpose < 1 || purpose > 6)) return studentError("Invalid attendance purpose");
  if (isCheckIn && !dateStr.length()) return studentError("Time not synced; retry");

  String userPath = "users/" + nim + "/";
  FirebaseJson patch, logData, timestampObj;
  timestampObj.set(".sv", "timestamp");
  logData.add("statusText", isCheckIn ? "Clocked In" : "Clocked Out");
  if (isCheckIn) logData.add("purpose", purpose);
  logData.set("timestamp", timestampObj);
  // Unique history key; timestamp field remains Firebase server time.
  char key[48];
  snprintf(key, sizeof(key), "A%08lX%08lX%08lX", (unsigned long)time(nullptr),
           (unsigned long)esp_random(), (unsigned long)esp_random());
  patch.add((userPath + "isStudentCheckedIn").c_str(), isCheckIn);
  patch.add((userPath + "attendanceHistory/" + key).c_str(), logData);
  if (isCheckIn) patch.add(("dailyCheckIns/" + dateStr + "/" + nim).c_str(), true);
  Firebase.RTDB.setMaxRetry(&fbdo, 0);
  Firebase.RTDB.setMaxErrorQueue(&fbdo, 0);
  if (!Firebase.RTDB.updateNodeSilent(&fbdo, "/", &patch)) {
    Serial.printf("[DB] Attendance not acknowledged; history key=%s\n", key);
    return studentReadError("Attendance write");
  }
  Serial.printf("[DB] Attendance saved: checkedIn=%d\n", isCheckIn);
  return true;
}

// ===============================================================================================
// SECTION 6: EQUIPMENT LOOKUP FUNCTION
// Controls: Item discovery, status checking, borrower information
// Database Path: /tools/{barcode}
// ===============================================================================================

String FB_GetItem(String barcode, String &itemStatus, String &borrowerID, String &borrowerName) {
  if (!Firebase.ready()) return "";
  String path = "/tools/" + barcode;

  if (Firebase.RTDB.getJSON(&fbdo, path.c_str())) {
    if (fbdo.dataType() == "json") {
      FirebaseJson &json = fbdo.to<FirebaseJson>();

      FirebaseJsonData nameData, statusData, idData, bNameData;

      if (json.get(nameData, "name")) { }
      else if (json.get(nameData, "itemName")) { }

      if (json.get(statusData, "itemStatus")) {
        itemStatus = statusData.stringValue;
      } else {
        itemStatus = "available";
      }

      if (json.get(idData, "currentBorrowerID")) {
        borrowerID = idData.stringValue;
      } else {
        borrowerID = "";
      }

      if (json.get(bNameData, "currentBorrowerName")) {
        borrowerName = bNameData.stringValue;
      } else {
        borrowerName = "";
      }
      return nameData.stringValue;
    }
  }

  itemStatus = "unregistered";
  borrowerID = "";
  borrowerName = "";
  return "UNREGISTERED";
}

// ===============================================================================================
// SECTION 7: EQUIPMENT BORROW FUNCTION
// Controls: Marking item as borrowed, updating borrower info, logging transaction
// ===============================================================================================

void FB_BorrowItem(String barcode, String itemName, String nim, String studentName) {
  if (!Firebase.ready()) return;

  String path = "/tools/" + barcode;
  FirebaseJson toolData;

  toolData.set("name", itemName);
  toolData.set("toolID", barcode);
  toolData.set("itemStatus", "borrowed");
  toolData.set("currentBorrowerID", nim);
  toolData.set("currentBorrowerName", studentName);

  FirebaseJson timestampObj;
  timestampObj.set(".sv", "timestamp");
  toolData.set("lastUpdated", timestampObj);

  Firebase.RTDB.updateNode(&fbdo, path.c_str(), &toolData);

  String statPath = "/tools/" + barcode + "/toolBorrowCount";
  FirebaseJson incrementObj;
  incrementObj.set(".sv/increment", 1);
  Firebase.RTDB.setJSON(&fbdo, statPath.c_str(), &incrementObj);

  String logPath = "/borrowingLog";
  FirebaseJson logData;

  logData.add("toolID", barcode);
  logData.add("name", itemName);
  logData.add("currentBorrowerID", nim);
  logData.add("currentBorrowerName", studentName);
  logData.add("action", "Borrowed");
  logData.set("timestamp", timestampObj);

  Firebase.RTDB.pushJSON(&fbdo, logPath.c_str(), &logData);
}

// ===============================================================================================
// SECTION 8: EQUIPMENT RETURN FUNCTION
// Controls: Marking item as available, clearing borrower info, logging transaction
// ===============================================================================================

void FB_ReturnItem(String barcode, String itemName, String borrowerID, String borrowerName) {
  if (!Firebase.ready()) return;

  String path = "/tools/" + barcode;
  FirebaseJson toolData;

  toolData.set("itemStatus", "available");
  toolData.set("currentBorrowerID", "");
  toolData.set("currentBorrowerName", "");

  FirebaseJson timestampObj;
  timestampObj.set(".sv", "timestamp");
  toolData.set("lastUpdated", timestampObj);

  Firebase.RTDB.updateNode(&fbdo, path.c_str(), &toolData);

  String logPath = "/borrowingLog";
  FirebaseJson logData;

  logData.add("toolID", barcode);
  logData.add("name", itemName);
  logData.add("currentBorrowerID", borrowerID);
  logData.add("currentBorrowerName", borrowerName);
  logData.add("action", "Returned");
  logData.set("timestamp", timestampObj);

  Firebase.RTDB.pushJSON(&fbdo, logPath.c_str(), &logData);
}

// ============================================================================
// V3: validated lookup + atomic multi-location borrowing/returning batch.
// ============================================================================
static bool validToolKey(const String& key) {
  if (key.length() == 0 || key.length() > 64) return false;
  for (unsigned int i = 0; i < key.length(); ++i) {
    char c = key[i];
    if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
  }
  return true;
}

static String dbError(const String& fallback) {
  String e = fbdo.errorReason();
  return e.length() ? e : fallback;
}

static bool readStringField(FirebaseJson& json, const char* key, String& out) {
  FirebaseJsonData d;
  if (!json.get(d, key) || d.type != "string") return false;
  out = d.stringValue;
  return true;
}

bool FB_ReadHandheld(const String& barcode, HandheldTool& item, String& error) {
  error = "";
  if (!validToolKey(barcode)) { error = "Invalid tool barcode"; return false; }
  if (!Firebase.ready()) { error = "Firebase not ready"; return false; }
  String path = "/tools/" + barcode;
  if (!Firebase.RTDB.getJSON(&fbdo, path.c_str()) || fbdo.dataType() != "json") {
    error = barcode + ": " + dbError("not found");
    return false;
  }
  FirebaseJson& json = fbdo.to<FirebaseJson>();
  HandheldTool result;
  result.barcode = barcode;
  if (!readStringField(json, "name", result.name)) readStringField(json, "itemName", result.name);
  if (!result.name.length() || !readStringField(json, "itemStatus", result.status)) {
    error = barcode + ": missing name/status"; return false;
  }
  readStringField(json, "currentBorrowerID", result.borrowerID);
  readStringField(json, "currentBorrowerName", result.borrowerName);
  if (result.status != "available" && result.status != "borrowed") {
    error = barcode + ": unavailable (" + result.status + ")"; return false;
  }
  if (result.status == "borrowed" && (!result.borrowerID.length() || !result.borrowerName.length())) {
    error = barcode + ": incomplete borrower data"; return false;
  }
  if (result.status == "available" && (result.borrowerID.length() || result.borrowerName.length())) {
    error = barcode + ": inconsistent borrower data"; return false;
  }
  item = result;
  return true;
}

static void addBorrowingLog(FirebaseJson& patch, const String& key,
    const HandheldTool& item, const String& nim, const String& name,
    const char* action, FirebaseJson& timestamp) {
  FirebaseJson log;
  log.add("toolID", item.barcode);
  log.add("name", item.name);
  log.add("currentBorrowerID", nim);
  log.add("currentBorrowerName", name);
  log.add("action", action);
  log.add("timestamp", timestamp);
  patch.add(("borrowingLog/" + key).c_str(), log);
}

bool FB_VerifyHandheld(const String& batchId, String& error) {
  error = "";
  if (!Firebase.ready()) { error = "Firebase not ready"; return false; }
  String path = "/borrowingLog/" + batchId + "_00_1/action";
  if (Firebase.RTDB.getString(&fbdo, path.c_str()) && fbdo.stringData() == "Borrowed") return true;
  error = "Not confirmed; check DB and Serial";
  return false;
}

HandheldCommitResult FB_CommitHandheld(const HandheldTool* items, int count,
    const String& nim, const String& studentName, const String& batchId, String& error) {
  error = "";
  if (!Firebase.ready() || !nim.length() || !studentName.length() ||
      count < 1 || count > MAX_HANDHELD_TOOLS || !validToolKey(batchId)) {
    error = "Invalid batch or Firebase not ready"; return HC_REJECTED;
  }
  FirebaseJson patch, timestamp, increment;
  timestamp.set(".sv", "timestamp");
  increment.set(".sv/increment", 1);
  for (int i = 0; i < count; ++i) {
    for (int j = 0; j < i; ++j) {
      if (items[i].barcode == items[j].barcode) { error = "Duplicate tool"; return HC_REJECTED; }
    }
    HandheldTool fresh;
    if (!FB_ReadHandheld(items[i].barcode, fresh, error)) return HC_REJECTED;
    if (fresh.status != items[i].status || fresh.borrowerID != items[i].borrowerID ||
        fresh.borrowerName != items[i].borrowerName || fresh.name != items[i].name) {
      error = fresh.barcode + ": changed; remove and rescan"; return HC_REJECTED;
    }
    if (fresh.status == "borrowed" && fresh.borrowerID == nim) {
      error = fresh.barcode + ": already yours"; return HC_REJECTED;
    }
    String path = "tools/" + fresh.barcode + "/";
    patch.add((path + "itemStatus").c_str(), "borrowed");
    patch.add((path + "currentBorrowerID").c_str(), nim);
    patch.add((path + "currentBorrowerName").c_str(), studentName);
    patch.add((path + "lastUpdated").c_str(), timestamp);
    patch.add((path + "toolBorrowCount").c_str(), increment);
    char suffix[8];
    snprintf(suffix, sizeof(suffix), "_%02d", i);
    String key = batchId + suffix;
    if (fresh.status == "borrowed") {
      addBorrowingLog(patch, key + "_0", fresh, fresh.borrowerID,
                      fresh.borrowerName, "Returned", timestamp);
    }
    addBorrowingLog(patch, key + "_1", fresh, nim, studentName, "Borrowed", timestamp);
  }
  Firebase.RTDB.setMaxRetry(&fbdo, 0);
  Firebase.RTDB.setMaxErrorQueue(&fbdo, 0);
  Serial.println("[BATCH] ID: " + batchId);
  if (Firebase.RTDB.updateNodeSilent(&fbdo, "/", &patch)) return HC_SAVED;
  int http = fbdo.httpCode();
  error = dbError("Batch write not acknowledged");
  Serial.printf("[BATCH] HTTP %d: %s\n", http, error.c_str());
  if (http == 400 || http == 401 || http == 403 || http == 404 || http == 413)
    return HC_REJECTED;
  return HC_UNCERTAIN;
}

HandheldCommitResult FB_CommitReturnHandheld(const HandheldTool* items, int count,
    const String& batchId, String& error) {
  error = "";
  if (!Firebase.ready() || count < 1 || count > MAX_HANDHELD_TOOLS || !validToolKey(batchId)) {
    error = "Invalid return batch or Firebase not ready"; return HC_REJECTED;
  }
  FirebaseJson patch, timestamp;
  timestamp.set(".sv", "timestamp");
  for (int i = 0; i < count; ++i) {
    for (int j = 0; j < i; ++j) {
      if (items[i].barcode == items[j].barcode) { error = "Duplicate tool"; return HC_REJECTED; }
    }
    HandheldTool fresh;
    if (!FB_ReadHandheld(items[i].barcode, fresh, error)) return HC_REJECTED;
    if (fresh.status != "borrowed") {
      error = fresh.barcode + ": not currently borrowed"; return HC_REJECTED;
    }
    if (fresh.status != items[i].status || fresh.borrowerID != items[i].borrowerID ||
        fresh.borrowerName != items[i].borrowerName || fresh.name != items[i].name) {
      error = fresh.barcode + ": changed; remove and rescan"; return HC_REJECTED;
    }
    String path = "tools/" + fresh.barcode + "/";
    patch.add((path + "itemStatus").c_str(), "available");
    patch.add((path + "currentBorrowerID").c_str(), "");
    patch.add((path + "currentBorrowerName").c_str(), "");
    patch.add((path + "lastUpdated").c_str(), timestamp);

    char suffix[12];
    snprintf(suffix, sizeof(suffix), "_%02d_0", i);
    addBorrowingLog(patch, batchId + suffix, fresh, fresh.borrowerID,
                    fresh.borrowerName, "Returned", timestamp);
  }
  Firebase.RTDB.setMaxRetry(&fbdo, 0);
  Firebase.RTDB.setMaxErrorQueue(&fbdo, 0);
  Serial.println("[RETURN BATCH] ID: " + batchId);
  if (Firebase.RTDB.updateNodeSilent(&fbdo, "/", &patch)) return HC_SAVED;
  int http = fbdo.httpCode();
  error = dbError("Return batch write not acknowledged");
  Serial.printf("[RETURN BATCH] HTTP %d: %s\n", http, error.c_str());
  if (http == 400 || http == 401 || http == 403 || http == 404 || http == 413)
    return HC_REJECTED;
  return HC_UNCERTAIN;
}