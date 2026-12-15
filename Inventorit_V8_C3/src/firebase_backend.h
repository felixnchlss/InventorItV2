// ===============================================================================================
// firebase.h - FIREBASE DATABASE INTERFACE DECLARATIONS
// Declares all functions for communicating with Firebase Realtime Database
// ===============================================================================================

#ifndef INVENTORIT_V5_DUAL_FIREBASE_H
#define INVENTORIT_V5_DUAL_FIREBASE_H

#define INVENTORIT_FIREBASE_API_VERSION 3

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <sys/time.h>
#include <time.h>
#include <stdio.h>
#include <utility>
constexpr unsigned IU_MAX_REQUEST=16384, IU_MAX_REPLY=4096;
inline uint32_t iuCrc(const String& s){uint32_t crc=0xFFFFFFFFu;for(unsigned i=0;i<s.length();i++){crc^=(uint8_t)s[i];for(int j=0;j<8;j++)crc=(crc>>1)^((crc&1)?0xEDB88320u:0u);}return ~crc;}
// Bounded header reader. Blank lines are synchronization markers.
inline bool iuLine(HardwareSerial& port,char* dst,size_t cap,uint32_t start,uint32_t timeout){
  size_t n=0;bool over=false;
  while(millis()-start<timeout){
    int b=port.read();if(b<0){delay(1);continue;}
    if(b=='\n'){if(n&&!over){dst[n]=0;return true;}n=0;over=false;continue;}
    if(b=='\r')continue;
    if(n+1<cap&&!over)dst[n++]=char(b);else over=true;
  }return false;
}
inline bool iuBody(HardwareSerial& port,String& dst,unsigned n,uint32_t start,uint32_t timeout){
  dst="";if(n&&!dst.reserve(n+1))return false;
  while(dst.length()<n&&millis()-start<timeout){int b=port.read();if(b<0){delay(1);continue;}if(!dst.concat((char)b))return false;}
  if(dst.length()!=n)return false;
  while(millis()-start<timeout){int b=port.read();if(b<0){delay(1);continue;}return b=='\n';}return false;
}



bool networkReady();
void directRequest(const String& method, const String& path, const String& body, int& code, String& response);
#ifndef FIREBASE_ERROR_PATH_NOT_EXIST
#define FIREBASE_ERROR_PATH_NOT_EXIST -1001
#endif
struct FirebaseJsonData { String type, stringValue; };
class FirebaseJson {
public:
  JsonDocument doc;
  template<class T> void add(const char* key, const T& v) { doc[String(key)].set(v); }
  void add(const char* key, const FirebaseJson& v) { doc[String(key)].set(v.doc.as<JsonVariantConst>()); }
  template<class T> void set(const char* key, const T& v) {
    // The existing code uses nested server-value increment, not a literal slash key.
    if (strcmp(key, ".sv/increment") == 0) doc[".sv"]["increment"].set(v);
    else add(key, v);
  }
  void set(const char* key, const FirebaseJson& v) { add(key, v); }
  bool get(FirebaseJsonData& out, const char* key) {
    JsonVariantConst v = doc[key];
    out.type = v.is<const char*>() ? "string" : v.isNull() ? "null" : "other";
    out.stringValue = v.is<const char*>() ? String(v.as<const char*>()) : String();
    return !v.isNull();
  }
};
class FirebaseData {
public:
  int code = 0;
  String raw, err;
  FirebaseJson json;
  int httpCode() const { return code; }
  String errorReason() const { return err; }
  String payload() const { return raw; }
  String dataType() const {
    JsonVariantConst v = json.doc.as<JsonVariantConst>();
    if (v.isNull()) return "null";
    if (v.is<bool>()) return "boolean";
    if (v.is<const char*>()) return "string";
    if (v.is<JsonObjectConst>()) return "json";
    if (v.is<JsonArrayConst>()) return "array";
    return "double"; // FB_GetNIM uses raw JSON digits, never 32-bit conversion.
  }
  String stringData() const { return json.doc.is<const char*>() ? String(json.doc.as<const char*>()) : String(); }
  bool boolData() const { return json.doc.as<bool>(); }
  String pushName() const { const char* p = json.doc["name"] | ""; return String(p); }
  template<class T> T& to() { return json; }
};

class LiteRTDB {
  bool request(FirebaseData* d,const char* method,const char* path,FirebaseJson* body=nullptr,bool silent=false) {
    d->json.doc.clear(); d->raw=""; d->err=""; d->code=0;
    String payload;
    if(body){
      size_t n=measureJson(body->doc);
      if(body->doc.overflowed() || n>IU_MAX_REQUEST || !payload.reserve(n+1) || serializeJson(body->doc,payload)!=n){d->code=400;d->err="JSON request too large / allocation failed";return false;}
    }
    String route=path; if(silent)route+="?print=silent";
    directRequest(method,route,payload,d->code,d->raw);
    if(d->code==204)return true;
    if(deserializeJson(d->json.doc,d->raw))d->err="Invalid JSON or incomplete HTTPS response";
    else if(d->code<200||d->code>=300){const char* e=d->json.doc["error"]|"Firebase HTTP error";d->err=String(e);}
    return d->code>=200&&d->code<300&&!d->err.length();
  }
public:
  bool get(FirebaseData* d,const char* p){return request(d,"GET",p);}
  bool getString(FirebaseData* d,const char* p){return get(d,p)&&d->dataType()=="string";}
  bool getJSON(FirebaseData* d,const char* p){return get(d,p)&&d->dataType()=="json";}
  bool setJSON(FirebaseData* d,const char* p,FirebaseJson* b){return request(d,"PUT",p,b);}
  bool pushJSON(FirebaseData* d,const char* p,FirebaseJson* b){return request(d,"POST",p,b);}
  bool updateNode(FirebaseData* d,const char* p,FirebaseJson* b){return request(d,"PATCH",p,b);}
  bool updateNodeSilent(FirebaseData* d,const char* p,FirebaseJson* b){return request(d,"PATCH",p,b,true);}
  void setMaxRetry(FirebaseData*,int){}
  void setMaxErrorQueue(FirebaseData*,int){}
};
class LiteFirebase {public: LiteRTDB RTDB; bool ready() const{return networkReady();}};
extern LiteFirebase Firebase;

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



// ===============================================================================================
// SECTION 1: FIREBASE GLOBAL OBJECTS
// Controls: Database connection, authentication, data handling
// ===============================================================================================

extern FirebaseData fbdo;

// ===============================================================================================
// SECTION 2: FIREBASE INITIALIZATION
// Called once during setup()
// ===============================================================================================
void Firebase_Init();

// ===============================================================================================
// SECTION 3: STUDENT CARD & ATTENDANCE FUNCTIONS
// Controls: Check-in/check-out, attendance records, student data lookup
// ===============================================================================================

String FB_GetNIM(String uid);
bool FB_GetStudent(String nim, String &name, bool &isCheckedIn);
bool FB_SetAttendance(String nim, bool isCheckIn, int purpose, String dateStr);
String FB_LastStudentError();
void FB_DiagnoseCardKeys(String uid);

// ===============================================================================================
// SECTION 4: EQUIPMENT BORROWING & RETURNING FUNCTIONS
// Controls: Item lookup, borrow/return operations, inventory status
// ===============================================================================================

String FB_GetItem(String barcode, String &itemStatus, String &borrowerID, String &borrowerName);
void FB_BorrowItem(String barcode, String itemName, String nim, String studentName);
void FB_ReturnItem(String barcode, String itemName, String borrowerID, String borrowerName);

// Strict lookup and atomic batch borrowing/returning for the non-touch HMI.
enum HandheldCommitResult { HC_SAVED, HC_REJECTED, HC_UNCERTAIN };
bool FB_ReadHandheld(const String& barcode, HandheldTool& item, String& error);
HandheldCommitResult FB_CommitHandheld(const HandheldTool* items, int count,
    const String& nim, const String& studentName, const String& batchId, String& error);
bool FB_VerifyHandheld(const String& batchId, String& error);
HandheldCommitResult FB_CommitReturnHandheld(const HandheldTool* items, int count,
    const String& batchId, String& error);

#endif
