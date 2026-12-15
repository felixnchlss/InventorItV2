#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <time.h>
#include <stdio.h>
#include <cstring>
#include <utility>
#include "firebase_backend.h"
#include <ArduinoJson.h>
inline void putTool(JsonObject obj,const HandheldTool& item){obj["barcode"]=item.barcode;obj["name"]=item.name;obj["status"]=item.status;obj["borrowerID"]=item.borrowerID;obj["borrowerName"]=item.borrowerName;}
inline bool getTool(JsonVariantConst obj,HandheldTool& item){
  if(!obj.is<JsonObjectConst>())return false;
  const char* keys[]={"barcode","name","status","borrowerID","borrowerName"};
  for(const char* k:keys)if(!obj[k].is<const char*>())return false;
  item.barcode=obj["barcode"].as<String>();item.name=obj["name"].as<String>();item.status=obj["status"].as<String>();item.borrowerID=obj["borrowerID"].as<String>();item.borrowerName=obj["borrowerName"].as<String>();return item.barcode.length()>0;
}

#include "secrets.h"
// Google Trust Services roots plus GlobalSign root; verify TLS, never setInsecure.
static const char FIREBASE_CA[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlk28xsBNJiGuiFzANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjEwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjEwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQC2EQKLHuOhd5s73L+UPreVp0A8of2C+X0yBoJx9vaMf/vo
27xqLpeXo4xL+Sv2sfnOhB2x+cWX3u+58qPpvBKJXqeqUqv4IyfLpLGcY9vXmX7w
Cl7raKb0xlpHDU0QM+NOsROjyBhsS+z8CZDfnWQpJSMHobTSPS5g4M/SCYe7zUjw
TcLCeoiKu7rPWRnWr4+wB7CeMfGCwcDfLqZtbBkOtdh+JhpFAz2weaSUKK0Pfybl
qAj+lug8aJRT7oM6iCsVlgmy4HqMLnXWnOunVmSPlk9orj2XwoSPwLxAwAtcvfaH
szVsrBhQf4TgTM2S0yDpM7xSma8ytSmzJSq0SPly4cpk9+aCEI3oncKKiPo4Zor8
Y/kB+Xj9e1x3+naH+uzfsQ55lVe0vSbv1gHR6xYKu44LtcXFilWr06zqkUspzBmk
MiVOKvFlRNACzqrOSbTqn3yDsEB750Orp2yjj32JgfpMpf/VjsPOS+C12LOORc92
wO1AK/1TD7Cn1TsNsYqiA94xrcx36m97PtbfkSIS5r762DL8EGMUUXLeXdYWk70p
aDPvOmbsB4om3xPXV2V4J95eSRQAogB/mqghtqmxlbCluQ0WEdrHbEg8QOB+DVrN
VjzRlwW5y0vtOUucxD/SVRNuJLDWcfr0wbrM7Rv1/oFB2ACYPTrIrnqYNxgFlQID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQU5K8rJnEaK0gnhS9SZizv8IkTcT4wDQYJKoZIhvcNAQEMBQADggIBAJ+qQibb
C5u+/x6Wki4+omVKapi6Ist9wTrYggoGxval3sBOh2Z5ofmmWJyq+bXmYOfg6LEe
QkEzCzc9zolwFcq1JKjPa7XSQCGYzyI0zzvFIoTgxQ6KfF2I5DUkzps+GlQebtuy
h6f88/qBVRRiClmpIgUxPoLW7ttXNLwzldMXG+gnoot7TiYaelpkttGsN/H9oPM4
7HLwEXWdyzRSjeZ2axfG34arJ45JK3VmgRAhpuo+9K4l/3wV3s6MJT/KYnAK9y8J
ZgfIPxz88NtFMN9iiMG1D53Dn0reWVlHxYciNuaCp+0KueIHoI17eko8cdLiA6Ef
MgfdG+RCzgwARWGAtQsgWSl4vflVy2PFPEz0tv/bal8xa5meLMFrUKTX5hgUvYU/
Z6tGn6D/Qqc6f1zLXbBwHSs09dR2CQzreExZBfMzQsNhFRAbd03OIozUhfJFfbdT
6u9AWpQKXCBfTkBdYiJ23//OYb2MI3jSNwLgjt7RETeJ9r/tSQdirpLsQBqvFAnZ
0E6yove+7u7Y/9waLd64NnHi/Hm3lCXRSHNboTXns5lndcEZOitHTtNCjv0xyBZm
2tIMPNuzjsmhDYAPexZ3FL//2wmUspO8IFgV6dtxQ/PeEMMA3KgqlbbC1j+Qa3bb
bP6MvPJwNQzcmRk13NfIRmPVNnGuV/u3gm3c
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlrsWNBCUaqxElqjANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjIwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjIwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQDO3v2m++zsFDQ8BwZabFn3GTXd98GdVarTzTukk3LvCvpt
nfbwhYBboUhSnznFt+4orO/LdmgUud+tAWyZH8QiHZ/+cnfgLFuv5AS/T3KgGjSY
6Dlo7JUle3ah5mm5hRm9iYz+re026nO8/4Piy33B0s5Ks40FnotJk9/BW9BuXvAu
MC6C/Pq8tBcKSOWIm8Wba96wyrQD8Nr0kLhlZPdcTK3ofmZemde4wj7I0BOdre7k
RXuJVfeKH2JShBKzwkCX44ofR5GmdFrS+LFjKBC4swm4VndAoiaYecb+3yXuPuWg
f9RhD1FLPD+M2uFwdNjCaKH5wQzpoeJ/u1U8dgbuak7MkogwTZq9TwtImoS1mKPV
+3PBV2HdKFZ1E66HjucMUQkQdYhMvI35ezzUIkgfKtzra7tEscszcTJGr61K8Yzo
dDqs5xoic4DSMPclQsciOzsSrZYuxsN2B6ogtzVJV+mSSeh2FnIxZyuWfoqjx5RW
Ir9qS34BIbIjMt/kmkRtWVtd9QCgHJvGeJeNkP+byKq0rxFROV7Z+2et1VsRnTKa
G73VululycslaVNVJ1zgyjbLiGH7HrfQy+4W+9OmTN6SpdTi3/UGVN4unUu0kzCq
gc7dGtxRcw1PcOnlthYhGXmy5okLdWTK1au8CcEYof/UVKGFPP0UJAOyh9OktwID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQUu//KjiOfT5nK2+JopqUVJxce2Q4wDQYJKoZIhvcNAQEMBQADggIBAB/Kzt3H
vqGf2SdMC9wXmBFqiN495nFWcrKeGk6c1SuYJF2ba3uwM4IJvd8lRuqYnrYb/oM8
0mJhwQTtzuDFycgTE1XnqGOtjHsB/ncw4c5omwX4Eu55MaBBRTUoCnGkJE+M3DyC
B19m3H0Q/gxhswWV7uGugQ+o+MePTagjAiZrHYNSVc61LwDKgEDg4XSsYPWHgJ2u
NmSRXbBoGOqKYcl3qJfEycel/FVL8/B/uWU9J2jQzGv6U53hkRrJXRqWbTKH7QMg
yALOWr7Z6v2yTcQvG99fevX4i8buMTolUVVnjWQye+mew4K6Ki3pHrTgSAai/Gev
HyICc/sgCq+dVEuhzf9gR7A/Xe8bVr2XIZYtCtFenTgCR2y59PYjJbigapordwj6
xLEokCZYCDzifqrXPW+6MYgKBesntaFJ7qBFVHvmJ2WZICGoo7z7GJa7Um8M7YNR
TOlZ4iBgxcJlkoKM8xAfDoqXvneCbT+PHV28SSe9zE8P4c52hgQjxcCMElv924Sg
JPFI/2R80L5cFtHvma3AH/vLrrw4IgYmZNralw4/KBVEqE8AyvCazM90arQ+POuV
7LXTWtiBmelDGDfrs7vRWGJB82bSj6p4lVQgw1oudCvV0b4YacCs1aTPObpRhANl
6WLAYv7YTVWW4tAR+kg0Eeye7QUd5MjWHYbL
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICCTCCAY6gAwIBAgINAgPluILrIPglJ209ZjAKBggqhkjOPQQDAzBHMQswCQYD
VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG
A1UEAxMLR1RTIFJvb3QgUjMwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw
WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz
IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjMwdjAQBgcqhkjOPQIBBgUrgQQAIgNi
AAQfTzOHMymKoYTey8chWEGJ6ladK0uFxh1MJ7x/JlFyb+Kf1qPKzEUURout736G
jOyxfi//qXGdGIRFBEFVbivqJn+7kAHjSxm65FSWRQmx1WyRRK2EE46ajA2ADDL2
4CejQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBTB8Sa6oC2uhYHP0/EqEr24Cmf9vDAKBggqhkjOPQQDAwNpADBmAjEA9uEglRR7
VKOQFhG/hMjqb2sXnh5GmCCbn9MN2azTL818+FsuVbu/3ZL3pAzcMeGiAjEA/Jdm
ZuVDFhOD3cffL74UOO0BzrEXGhF16b0DjyZ+hOXJYKaV11RZt+cRLInUue4X
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICCTCCAY6gAwIBAgINAgPlwGjvYxqccpBQUjAKBggqhkjOPQQDAzBHMQswCQYD
VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG
A1UEAxMLR1RTIFJvb3QgUjQwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw
WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz
IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjQwdjAQBgcqhkjOPQIBBgUrgQQAIgNi
AATzdHOnaItgrkO4NcWBMHtLSZ37wWHO5t5GvWvVYRg1rkDdc/eJkTBa6zzuhXyi
QHY7qca4R9gq55KRanPpsXI5nymfopjTX15YhmUPoYRlBtHci8nHc8iMai/lxKvR
HYqjQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBSATNbrdP9JNqPV2Py1PsVq8JQdjDAKBggqhkjOPQQDAwNpADBmAjEA6ED/g94D
9J+uHXqnLrmvT/aDHQ4thQEd0dlq7A/Cr8deVl5c1RxYIigL9zC2L7F8AjEA8GE8
p/SgguMh1YQdc4acLa/KNJvxn7kjNuK8YAOdgLOaVsjh4rsUecrNIdSUtUlD
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIDdTCCAl2gAwIBAgILBAAAAAABFUtaw5QwDQYJKoZIhvcNAQEFBQAwVzELMAkG
A1UEBhMCQkUxGTAXBgNVBAoTEEdsb2JhbFNpZ24gbnYtc2ExEDAOBgNVBAsTB1Jv
b3QgQ0ExGzAZBgNVBAMTEkdsb2JhbFNpZ24gUm9vdCBDQTAeFw05ODA5MDExMjAw
MDBaFw0yODAxMjgxMjAwMDBaMFcxCzAJBgNVBAYTAkJFMRkwFwYDVQQKExBHbG9i
YWxTaWduIG52LXNhMRAwDgYDVQQLEwdSb290IENBMRswGQYDVQQDExJHbG9iYWxT
aWduIFJvb3QgQ0EwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIBAQDaDuaZ
jc6j40+Kfvvxi4Mla+pIH/EqsLmVEQS98GPR4mdmzxzdzxtIK+6NiY6arymAZavp
xy0Sy6scTHAHoT0KMM0VjU/43dSMUBUc71DuxC73/OlS8pF94G3VNTCOXkNz8kHp
1Wrjsok6Vjk4bwY8iGlbKk3Fp1S4bInMm/k8yuX9ifUSPJJ4ltbcdG6TRGHRjcdG
snUOhugZitVtbNV4FpWi6cgKOOvyJBNPc1STE4U6G7weNLWLBYy5d4ux2x8gkasJ
U26Qzns3dLlwR5EiUWMWea6xrkEmCMgZK9FGqkjWZCrXgzT/LCrBbBlDSgeF59N8
9iFo7+ryUp9/k5DPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNVHRMBAf8E
BTADAQH/MB0GA1UdDgQWBBRge2YaRQ2XyolQL30EzTSo//z9SzANBgkqhkiG9w0B
AQUFAAOCAQEA1nPnfE920I2/7LqivjTFKDK1fPxsnCwrvQmeU79rXqoRSLblCKOz
yj1hTdNGCbM+w6DjY1Ub8rrvrTnhQ7k4o+YviiY776BQVvnGCv04zcQLcFGUl5gE
38NflNUVyRRBnMRddWQVDf9VMOyGj/8N7yy5Y0b2qvzfvGn9LhJIZJrglfCm7ymP
AbEVtQwdpf5pLGkkeB6zpxxxYu7KyJesF12KwvhHhm4qxFYxldBniYUr+WymXUad
DKqC5JlR3XC321Y9YeRq4VzW9v493kHMB65jUr9TU/Qr6cf9tveCX4XSQRjbgbME
HMUfpIBvFSDJ3gyICh3WZlXi/EjJKSZp4A==
-----END CERTIFICATE-----
)PEM";


// Persistent HTTPS objects: both must outlive individual requests.
// All RTDB calls run on the gateway loop task, not the Wi-Fi event callback.
static WiFiClientSecure firebaseTls;
static HTTPClient firebaseHttp;
static uint32_t lastHttpsUse=0;
static bool httpsUsed=false;
static void closeFirebaseHttps(){
  firebaseHttp.setReuse(false);
  firebaseHttp.end();
  firebaseTls.stop();
  httpsUsed=false;
}

// USB CDC Serial = debug, UART1 = wired main ESP32. No Bluetooth on C3.
static HardwareSerial gatewayUart(1);
// Match the current physical wiring: C3 RX20 / TX21, main RX16 / TX26.
constexpr int GATEWAY_RX = 20;
constexpr int GATEWAY_TX = 21;
static bool localTest = false;
static unsigned long rxFrames = 0, txFrames = 0;
static String usbCommand;
static uint32_t lastWifiAttempt=0;
static bool wasWifi=false;
static bool wasReady=false;
// Callback runs in the Arduino Wi-Fi event task. No network calls here.
static void onGatewayWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info){
  switch(event){
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      Serial.println("[WIFI] Associated with access point; waiting for DHCP");
      break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      Serial.printf("[WIFI] disconnected reason=%u\n", (unsigned)info.wifi_sta_disconnected.reason);
      break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      Serial.println("[WIFI] DHCP address acquired");
      break;
    default: break;
  }
}
bool networkReady(){return WiFi.status()==WL_CONNECTED && time(nullptr)>=1700000000;}
static void serviceNetwork(){
  bool connected=WiFi.status()==WL_CONNECTED;
  if(connected&&!wasWifi){Serial.print("[WIFI] connected: ");Serial.println(WiFi.localIP());configTzTime("WIB-7","pool.ntp.org","time.google.com");}
  if(!connected && millis()-lastWifiAttempt>=25000){
    lastWifiAttempt=millis();
    Serial.printf("[WIFI] Retrying connection; status=%d\n", (int)WiFi.status());
    WiFi.begin(GATEWAY_WIFI_SSID,GATEWAY_WIFI_PASS);
  }
  wasWifi=connected;
  const bool ready=networkReady();
  if(ready && !wasReady) Serial.printf("[NTP] Ready; gateway heap=%u largest=%u\n",(unsigned)ESP.getFreeHeap(),(unsigned)ESP.getMaxAllocHeap());
  if(!ready && wasReady){closeFirebaseHttps();Serial.println("[NET] Gateway offline");}
  // Retain connections between nearby requests, but release idle TLS buffers.
  if(httpsUsed && millis()-lastHttpsUse>=30000UL)closeFirebaseHttps();
  wasReady=ready;
}
static void reply(unsigned long id,int code,const String& body){
  if(localTest){
    Serial.printf("[LOCAL FIREBASE] HTTP=%d responseBytes=%u ready=%d\n",code,(unsigned)body.length(),(int)networkReady());
    if(code==200) Serial.println(body=="null"?"[LOCAL FIREBASE] Lookup OK, but UID not registered":"[LOCAL FIREBASE] Read OK; value hidden for privacy");
    if(code==503) Serial.println(networkReady()?"[LOCAL] Service unavailable":"[LOCAL] Wi-Fi or NTP not ready");
    return;
  }
  ++txFrames;
  Serial.printf("[UART TX] id=%lu HTTP=%d ready=%d bytes=%u\n",id,code,(int)networkReady(),(unsigned)body.length());
  gatewayUart.printf("\nIR1 %lu %d %d %lu %u %08lX\n",id,code,(int)networkReady(),(unsigned long)time(nullptr),(unsigned)body.length(),(unsigned long)iuCrc(body));
  if(body.length())gatewayUart.write((const uint8_t*)body.c_str(),body.length());
  gatewayUart.write('\n');
}
static void fail(unsigned long id,int code,const char* error){
  // All callers pass fixed messages without JSON special characters.
  reply(id,code,String("{\"error\":\"")+error+"\"}");
}
static bool keyOK(const String& k){if(!k.length()||k.length()>64)return false;for(unsigned i=0;i<k.length();i++){char x=k[i];if(!((x>='0'&&x<='9')||(x>='A'&&x<='Z')||(x>='a'&&x<='z')||x=='_'||x=='-'))return false;}return true;}
static bool pathAllowed(const String& method,const String& path){
  if(method=="POST")return path=="/3DPrinterUsageLog"||path=="/borrowingLog";
  if(method=="PATCH"&&path=="/")return true; // Trusted wired master sends atomic multi-location update.
  if(!path.startsWith("/"))return false;
  int p=path.indexOf('/',1);if(p<0)return false;
  String collection=path.substring(1,p), tail=path.substring(p+1);
  int q=tail.indexOf('/');String key=q<0?tail:tail.substring(0,q), field=q<0?String(""):tail.substring(q+1);
  if(!keyOK(key))return false;
  if(method=="GET"){
    if(collection=="cardIDtostudentNo"||collection=="tools")return !field.length();
    if(collection=="users")return field=="studentName"||field=="isStudentCheckedIn";
    if(collection=="3DPrinters")return field=="name";
    if(collection=="borrowingLog")return field=="action";
  }
  if(method=="PATCH")return collection=="tools"&&!field.length();
  if(method=="PUT")return collection=="tools"&&field=="toolBorrowCount";
  return false;
}
// Bound HTTP response RAM even when the remote server omits Content-Length.
class BoundedReply:public Stream{
public:
  String data;bool tooLarge=false;
  int available()override{return 0;}int read()override{return -1;}int peek()override{return -1;}void flush()override{}
  size_t write(uint8_t b)override{return write(&b,1);}
  size_t write(const uint8_t* p,size_t n)override{
    if(n>IU_MAX_REPLY-data.length()){tooLarge=true;return 0;}
    if(!data.concat((const char*)p,(unsigned)n)){tooLarge=true;return 0;}return n;
  }
};
void directRequest(const String& method, const String& inputPath, const String& body, int& code, String& response){
  String path=inputPath;
  auto finish=[&](int status,const String& value){code=status;response=value;};
  auto failure=[&](int status,const char* message){code=status;response=String("{\"error\":\"")+message+"\"}";};
  bool silent=path.endsWith("?print=silent");if(silent)path.remove(path.length()-13);
  if(!pathAllowed(method,path)||(silent&&method!="PATCH")||(method=="GET"&&body.length())||(method!="GET"&&!body.length())){failure(400,"Unsupported RTDB request");return;}
  if(!networkReady()){failure(503,"C3 WiFi or NTP not ready");return;}
  // Auth stays on C3; never log the URL or its token. All traffic to Firebase uses verified HTTPS.
  String base=GATEWAY_FIREBASE_URL; while(base.endsWith("/"))base.remove(base.length()-1);
  String url=base+path+".json?auth="+GATEWAY_FIREBASE_AUTH;
  if(silent||(method=="PATCH"&&path=="/"))url+="&print=silent";
  const uint32_t started=millis();
  // A stale keep-alive connection is safe to retry only for reads.
  // Never automatically repeat PATCH/POST/PUT after an uncertain response.
  for(int attempt=0;attempt<2;++attempt){
    const bool reused=httpsUsed && firebaseTls.connected();
    if(!reused)closeFirebaseHttps();
    firebaseHttp.setReuse(true);
    if(!firebaseHttp.begin(firebaseTls,url)){
      closeFirebaseHttps();failure(502,"HTTPS begin failed");return;
    }
    firebaseHttp.setConnectTimeout(5000);
    firebaseHttp.setTimeout(10000);
    firebaseHttp.addHeader("Content-Type","application/json");
    const uint32_t sentAt=millis();
    int status=firebaseHttp.sendRequest(method.c_str(),(uint8_t*)body.c_str(),body.length());
    const uint32_t headersMs=millis()-sentAt;
    if(status<=0){
      Serial.printf("[TLS/HTTP] %s\n",HTTPClient::errorToString(status).c_str());
      closeFirebaseHttps();
      if(method=="GET" && reused && attempt==0 && networkReady()){
        Serial.println("[PERF] Stale connection: retrying read once");continue;
      }
      failure(502,"Firebase connection failed; write outcome unknown");return;
    }
    if(status!=204 && firebaseHttp.getSize()>(int)IU_MAX_REPLY){
      closeFirebaseHttps();failure(502,"Firebase reply too large; write outcome unknown");return;
    }
    BoundedReply result;
    int n=status==204?0:firebaseHttp.writeToStream(&result);
    if(n<0||result.tooLarge||n!=(int)result.data.length()){
      closeFirebaseHttps();
      if(method=="GET" && reused && attempt==0 && networkReady()){
        Serial.println("[PERF] Incomplete read: retrying once");continue;
      }
      failure(502,"Incomplete Firebase reply; write outcome unknown");return;
    }
    // Response has been consumed; end() keeps the socket only if the server allows reuse.
    firebaseHttp.end();
    lastHttpsUse=millis();httpsUsed=firebaseTls.connected();
    Serial.printf("[RTDB] %s %s -> %d heap=%u\n",method.c_str(),path.c_str(),status,(unsigned)ESP.getFreeHeap());
    Serial.printf("[PERF] %s connection=%s headers=%lu ms total=%lu ms kept=%d\n",
      method.c_str(),reused?"warm":"cold",(unsigned long)headersMs,
      (unsigned long)(millis()-started),(int)httpsUsed);
    finish(status,result.data);return;
  }
  failure(502,"Firebase read failed");
}

static void handle(unsigned long id,String method,String path,const String& body){
  if(method=="PING"&&path=="/"&&!body.length()){
    if(networkReady())reply(id,200,"{\"ready\":true,\"rpcVersion\":9}");
    else fail(id,503,WiFi.status()==WL_CONNECTED?"Waiting for NTP":"C3 WiFi disconnected");return;
  }
  if(method!="RPC"){fail(id,400,"V9 RPC firmware required on main ESP32");return;}
  Serial.printf("[RPC] %s\n",path.c_str());
  if(!networkReady()){fail(id,503,"C3 WiFi or NTP not ready");return;}
  JsonDocument a,r;
  if(deserializeJson(a,body)||!a.is<JsonObject>()){fail(id,400,"Invalid RPC JSON");return;}
  String error;bool ok=false;
  auto str=[&](const char* key){return a[key].is<const char*>() ? a[key].as<String>() : String();};
  if(path=="/GET_NIM"){
    String nim=FB_GetNIM(str("uid"));ok=nim.length()>0;r["nim"]=nim;error=FB_LastStudentError();
  }else if(path=="/GET_STUDENT"){
    String name;bool checked=false;ok=FB_GetStudent(str("nim"),name,checked);r["name"]=name;r["checkedIn"]=checked;error=FB_LastStudentError();
  }else if(path=="/ATTENDANCE"){
    if(!a["checkIn"].is<bool>()||!a["purpose"].is<int>()){fail(id,400,"Invalid attendance arguments");return;}
    // Date is computed on C3 from synced WIB clock, never from an untrusted UI value.
    time_t now=time(nullptr);struct tm t;localtime_r(&now,&t);char date[11];strftime(date,sizeof(date),"%Y-%m-%d",&t);
    ok=FB_SetAttendance(str("nim"),a["checkIn"].as<bool>(),a["purpose"].as<int>(),String(date));error=FB_LastStudentError();
  }else if(path=="/DIAG_CARD"){
    FB_DiagnoseCardKeys(str("uid"));ok=true;
  }else if(path=="/READ_TOOL"){
    HandheldTool item;ok=FB_ReadHandheld(str("barcode"),item,error);if(ok)putTool(r["item"].to<JsonObject>(),item);
  }else if(path=="/VERIFY_BATCH"){
    if(!keyOK(str("batch"))){fail(id,400,"Invalid batch ID");return;}ok=FB_VerifyHandheld(str("batch"),error);
  }else if(path=="/BORROW_BATCH"||path=="/RETURN_BATCH"){
    JsonArrayConst arr=a["items"].as<JsonArrayConst>();int n=arr.size();
    if(n<1||n>MAX_HANDHELD_TOOLS){fail(id,400,"Invalid batch size");return;}
    HandheldTool items[MAX_HANDHELD_TOOLS];for(int i=0;i<n;i++)if(!getTool(arr[i],items[i])){fail(id,400,"Invalid tool snapshot");return;}
    HandheldCommitResult result=path=="/BORROW_BATCH"?FB_CommitHandheld(items,n,str("nim"),str("name"),str("batch"),error):FB_CommitReturnHandheld(items,n,str("batch"),error);
    r["commit"]=(int)result;ok=result==HC_SAVED;
  }else if(path=="/PRINTER_NAME"){
    if(!keyOK(str("id"))){fail(id,400,"Invalid printer ID");return;}
    String p="/3DPrinters/"+str("id")+"/name";ok=Firebase.RTDB.getString(&fbdo,p.c_str());if(ok)r["name"]=fbdo.stringData();else error=fbdo.errorReason();
  }else if(path=="/PRINTER_LOG"){
    String nim=str("nim"),uid=str("uid"),student=str("name"),tool=str("id"),printer=str("printer"),material=str("material");
    int purpose=a["purpose"]|-1,hours=a["hours"]|-1,minutes=a["minutes"]|-1,grams=a["grams"]|-1;
    if(!keyOK(nim)||!keyOK(uid)||!keyOK(tool)||!student.length()||!printer.length()||purpose<1||purpose>5||hours<0||hours>1000||minutes<0||minutes>59||grams<0||grams>1000000||(material!="PLA"&&material!="PETG"&&material!="TPU")){fail(id,400,"Invalid printer log arguments");return;}
    time_t now=time(nullptr);struct tm t;localtime_r(&now,&t);char ts[25];strftime(ts,sizeof(ts),"%Y-%m-%d %H:%M:%S",&t);
    FirebaseJson logData,serverTs;serverTs.set(".sv","timestamp");
    logData.add("cardUid",uid);logData.add("studentName",student);logData.add("studentNo",nim);logData.add("submittedAt",String(ts));logData.add("toolBorrowed",tool);logData.add("toolId",tool);logData.add("printerName",printer);logData.add("purpose",purpose);logData.add("purposeLabel",PRINTER_PURPOSES[purpose-1]);logData.add("material",material);logData.add("duration",String(hours)+"h "+String(minutes)+"m");logData.add("durationHours",hours);logData.add("durationMinutes",minutes);logData.add("durationTotalMinutes",hours*60+minutes);logData.add("weight",grams);logData.add("gramsUsed",grams);logData.set("timestamp",serverTs);
    ok=Firebase.RTDB.pushJSON(&fbdo,"/3DPrinterUsageLog",&logData);if(!ok)error=fbdo.errorReason();else r["key"]=fbdo.pushName();
  }else{fail(id,400,"Unknown RPC operation");return;}
  r["ok"]=ok;if(!ok)r["error"]=error.length()?error:String("Database operation failed");
  String result;size_t n=measureJson(r);if(r.overflowed()||n>IU_MAX_REPLY||!result.reserve(n+1)||serializeJson(r,result)!=n){fail(id,502,"RPC response allocation failed; outcome unknown");return;}
  reply(id,200,result); // HTTP=200 here means valid RPC response, not necessarily successful DB write.
}
static void usbStatus(){
  Serial.printf("[STATUS] RX=%d TX=%d baud=115200 WiFi=%d NTP=%d RXframes=%lu TXframes=%lu heap=%u\n",
    GATEWAY_RX,GATEWAY_TX,(int)WiFi.status(),(int)(time(nullptr)>=1700000000),rxFrames,txFrames,(unsigned)ESP.getFreeHeap());
  if(WiFi.status()==WL_CONNECTED){Serial.print("[STATUS] IP=");Serial.println(WiFi.localIP());}
}
static void serviceUsb(){
  while(Serial.available()){
    int c=Serial.read();
    if(c=='\r'||c=='\n'){
      if(!usbCommand.length())continue;
      usbCommand.trim();
      if(usbCommand=="status")usbStatus();
      else if(usbCommand.startsWith("test:card:")){
        String uid=usbCommand.substring(10);uid.trim();uid.toUpperCase();
        if(!keyOK(uid)){Serial.println("[LOCAL] Invalid UID");}
        else{
          Serial.println("[LOCAL] Read-only Firebase test (no UART needed)");
          int code=0;String response;directRequest("GET",String("/cardIDtostudentNo/")+uid,"",code,response);localTest=true;reply(0,code,response);localTest=false;
        }
      }else Serial.println("Commands: status | test:card:<UID>");
      usbCommand="";
    }else if(c>=32&&c<=126){if(usbCommand.length()<100)usbCommand+=(char)c;else usbCommand="";}
  }
}
void setup(){
  Serial.begin(115200);
  gatewayUart.setRxBufferSize(4096);gatewayUart.begin(115200,SERIAL_8N1,GATEWAY_RX,GATEWAY_TX);
  Firebase_Init();
  WiFi.persistent(false);
  WiFi.onEvent(onGatewayWiFiEvent);
  WiFi.mode(WIFI_STA);
  // Preserve the working C3 Super Mini radio settings.
  WiFi.setAutoReconnect(false);
  WiFi.setSleep(false);
  bool powerOK=WiFi.setTxPower(WIFI_POWER_2dBm);
  Serial.printf("[WIFI] TX power 2 dBm: %s\n",powerOK?"OK":"FAILED");
  firebaseTls.setCACert(FIREBASE_CA);
  firebaseTls.setHandshakeTimeout(10);
  Serial.printf("[WIFI] Starting STA; SSID length=%u\n", (unsigned)strlen(GATEWAY_WIFI_SSID));
  WiFi.begin(GATEWAY_WIFI_SSID,GATEWAY_WIFI_PASS);lastWifiAttempt=millis();
  Serial.printf("[BOOT] V9 C3 RPC gateway RX%d TX%d 115200; commands: status | test:card:<UID>\n",GATEWAY_RX,GATEWAY_TX);
}
void loop(){
  serviceNetwork();serviceUsb();
  static uint32_t lastStatus=0;
  if(millis()-lastStatus>=10000){lastStatus=millis();usbStatus();}
  if(!gatewayUart.available()){delay(2);return;}
  char header[180],method[10],path[140];unsigned long id=0,checksum=0;unsigned n=0;
  uint32_t start=millis();
  if(!iuLine(gatewayUart,header,sizeof(header),start,1500)){Serial.println("[UART RX] bytes arrived but header timeout");return;}
  if(sscanf(header,"IQ1 %lu %9s %139s %u %lx",&id,method,path,&n,&checksum)!=5){Serial.println("[UART RX] invalid request header");return;}
  ++rxFrames;
  Serial.printf("[UART RX] id=%lu method=%s bytes=%u\n",id,method,n);
  if(n>IU_MAX_REQUEST){fail(id,413,"UART payload too large");return;}
  String body;
  if(!iuBody(gatewayUart,body,n,millis(),4000)||iuCrc(body)!=(uint32_t)checksum){Serial.println("[UART RX] body or CRC mismatch");fail(id,400,"UART frame checksum or length error");return;}
  uint32_t rpcStart=millis();
  handle(id,method,path,body);
  if (strcmp(method, "RPC") == 0) {
    Serial.printf(
        "[PERF] RPC %s total=%lu ms\n",
        path,
        (unsigned long)(millis() - rpcStart)
    );
}
}
