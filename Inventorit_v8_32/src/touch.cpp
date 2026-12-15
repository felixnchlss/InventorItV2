#include "touch.h"
#include <SPI.h>
#include <Preferences.h>
#include <math.h>

// Separate touch MISO, exactly as the supplied touchscreen test.
namespace {
constexpr int LCD_CS=15,LCD_MISO=19,SCK_PIN=18,MOSI_PIN=23;
constexpr int TOUCH_CS_PIN=32,TOUCH_MISO_PIN=27,TOUCH_IRQ_PIN=13;
constexpr int W=480,H=320,MARGIN=25,PRESSURE_MIN=300;
TFT_eSPI *screen=nullptr;
struct Sample {int rx=0,ry=0,pressure=0;};
struct Point {float x,y;};
struct Cal {uint32_t magic;Point centre,horizontal,vertical;};
Cal cal{};float determinant=0;bool ready=false,calibrating=false;
const Point targets[4]={{25,25},{454,25},{454,294},{25,294}};
Point raw[4];int corner=0,count=0,sx=0,sy=0;bool waitUp=false;uint32_t started=0,lastSample=0;
bool held=false,inhibit=false;int tapX=0,tapY=0;uint32_t releaseSince=0;
uint8_t transferTouch(uint8_t value){uint8_t result=0;for(int bit=7;bit>=0;--bit){digitalWrite(MOSI_PIN,(value>>bit)&1);delayMicroseconds(1);digitalWrite(SCK_PIN,HIGH);delayMicroseconds(1);result=(result<<1)|digitalRead(TOUCH_MISO_PIN);digitalWrite(SCK_PIN,LOW);}return result;}
uint16_t readADC(uint8_t cmd){digitalWrite(TOUCH_CS_PIN,LOW);transferTouch(cmd);uint16_t val=uint16_t(transferTouch(0))<<8;val|=transferTouch(0);digitalWrite(TOUCH_CS_PIN,HIGH);delayMicroseconds(2);return(val>>3)&0xFFF;}
int medianADC(uint8_t cmd){int a[5];readADC(cmd);for(int &v:a)v=readADC(cmd);for(int i=1;i<5;i++){int v=a[i],j=i;while(j>0&&a[j-1]>v){a[j]=a[j-1];--j;}a[j]=v;}return a[2];}
bool readTouch(Sample &out){if(digitalRead(TOUCH_IRQ_PIN)!=LOW)return false;digitalWrite(LCD_CS,HIGH);digitalWrite(TOUCH_CS_PIN,HIGH);SPI.end();pinMode(SCK_PIN,OUTPUT);pinMode(MOSI_PIN,OUTPUT);pinMode(TOUCH_MISO_PIN,INPUT);digitalWrite(SCK_PIN,LOW);digitalWrite(MOSI_PIN,LOW);int z1=readADC(0xB0),z2=readADC(0xC0);Sample s;s.rx=medianADC(0xD0);s.ry=medianADC(0x90);s.pressure=z1+4095-z2;delayMicroseconds(20);bool valid=digitalRead(TOUCH_IRQ_PIN)==LOW&&z1>0&&z2>=z1&&s.pressure>PRESSURE_MIN&&s.rx>0&&s.rx<4095&&s.ry>0&&s.ry<4095;digitalWrite(TOUCH_CS_PIN,HIGH);SPI.begin(SCK_PIN,LCD_MISO,MOSI_PIN,-1);if(valid)out=s;return valid;}
bool validate(const Cal &c){float d=c.horizontal.x*c.vertical.y-c.horizontal.y*c.vertical.x;return c.magic==0x49543431&&isfinite(d)&&fabsf(d)>=500000&&isfinite(c.centre.x)&&isfinite(c.centre.y);}
void drawTarget(){screen->fillScreen(TFT_WHITE);screen->setTextFont(4);screen->setTextSize(1);screen->setTextDatum(MC_DATUM);screen->setTextColor(TFT_BLACK,TFT_WHITE);screen->drawString("Touch calibration",240,105);screen->drawString("Hold cross, then release",240,145);screen->drawString(String(corner+1)+" / 4",240,185);screen->setTextFont(2);screen->drawString("Serial: skipcal to skip",240,225);int x=targets[corner].x,y=targets[corner].y;screen->drawCircle(x,y,10,TFT_RED);screen->drawFastHLine(x-13,y,27,TFT_RED);screen->drawFastVLine(x,y-13,27,TFT_RED);}
bool fit(){Cal c{};c.magic=0x49543431;c.centre={(raw[0].x+raw[1].x+raw[2].x+raw[3].x)/4,(raw[0].y+raw[1].y+raw[2].y+raw[3].y)/4};c.horizontal={(raw[1].x+raw[2].x-raw[0].x-raw[3].x)/2,(raw[1].y+raw[2].y-raw[0].y-raw[3].y)/2};c.vertical={(raw[2].x+raw[3].x-raw[0].x-raw[1].x)/2,(raw[2].y+raw[3].y-raw[0].y-raw[1].y)/2};if(!validate(c))return false;for(int i=0;i<4;i++){float u=(i==1||i==2)?.5f:-.5f,v=i>=2?.5f:-.5f;if(fabsf(raw[i].x-(c.centre.x+u*c.horizontal.x+v*c.vertical.x))>180||fabsf(raw[i].y-(c.centre.y+u*c.horizontal.y+v*c.vertical.y))>180)return false;}cal=c;determinant=c.horizontal.x*c.vertical.y-c.horizontal.y*c.vertical.x;ready=true;Preferences p;if(p.begin("it-touch",false)){p.putBytes("affine-r3",&cal,sizeof(cal));p.end();}return true;}
}
void touchBegin(TFT_eSPI &display){screen=&display;pinMode(LCD_CS,OUTPUT);digitalWrite(LCD_CS,HIGH);pinMode(TOUCH_CS_PIN,OUTPUT);digitalWrite(TOUCH_CS_PIN,HIGH);pinMode(TOUCH_MISO_PIN,INPUT);pinMode(TOUCH_IRQ_PIN,INPUT_PULLUP);SPI.begin(SCK_PIN,LCD_MISO,MOSI_PIN,-1);Preferences p;if(p.begin("it-touch",true)){if(p.getBytesLength("affine-r3")==sizeof(cal))p.getBytes("affine-r3",&cal,sizeof(cal));p.end();}ready=validate(cal);if(ready)determinant=cal.horizontal.x*cal.vertical.y-cal.horizontal.y*cal.vertical.x;}
bool touchCalibrated(){return ready;}
bool touchCalibrating(){return calibrating;}
void touchStartCalibration(){calibrating=true;corner=count=sx=sy=0;waitUp=true;started=millis();held=false;releaseSince=0;drawTarget();Serial.println("[TOUCH] Hold each cross; skipcal cancels");}
void touchCancelCalibration(){calibrating=false;held=false;releaseSince=0;}
bool touchCalibrationTick(){if(!calibrating)return false;if(millis()-started>90000){touchCancelCalibration();Serial.println("[TOUCH] Calibration timeout; use calibrate to retry");return true;}if(millis()-lastSample<15)return false;lastSample=millis();if(waitUp){if(digitalRead(TOUCH_IRQ_PIN)==HIGH){waitUp=false;if(count>=8){if(++corner==4){if(fit()){touchCancelCalibration();Serial.println("[TOUCH] Calibration saved");return true;}corner=0;Serial.println("[TOUCH] Bad fit; repeat");}drawTarget();count=sx=sy=0;}}return false;}Sample s;if(!readTouch(s)){count=sx=sy=0;return false;}if(count&&(abs(s.rx-sx/count)>100||abs(s.ry-sy/count)>100))count=sx=sy=0;sx+=s.rx;sy+=s.ry;if(++count>=8){raw[corner]={float(sx)/count,float(sy)/count};waitUp=true;screen->fillCircle(targets[corner].x,targets[corner].y,5,TFT_BLUE);}return false;}
void touchInvalidateContact(){held=false;releaseSince=0;inhibit=digitalRead(TOUCH_IRQ_PIN)==LOW;}
bool touchTap(int &x,int &y){if(!ready||calibrating)return false;if(inhibit){if(digitalRead(TOUCH_IRQ_PIN)==HIGH)inhibit=false;return false;}Sample s;if(readTouch(s)){if(!held){float dx=s.rx-cal.centre.x,dy=s.ry-cal.centre.y;float u=(dx*cal.vertical.y-dy*cal.vertical.x)/determinant+.5f,v=(cal.horizontal.x*dy-cal.horizontal.y*dx)/determinant+.5f;tapX=constrain(int(lroundf(MARGIN+u*(W-1-2*MARGIN))),0,W-1);tapY=constrain(int(lroundf(MARGIN+v*(H-1-2*MARGIN))),0,H-1);held=true;}releaseSince=0;return false;}if(!held)return false;if(digitalRead(TOUCH_IRQ_PIN)==LOW){releaseSince=0;return false;}if(!releaseSince)releaseSince=millis();if(millis()-releaseSince<45)return false;held=false;releaseSince=0;x=tapX;y=tapY;return true;}

