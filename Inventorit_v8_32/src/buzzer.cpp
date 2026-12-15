#include "buzzer.h"
#include "device.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
namespace {
QueueHandle_t pulses=nullptr;
void output(bool on){
#if BUZZER_PASSIVE
  ledcWriteTone(6,on?2400:0);
#else
  digitalWrite(BUZZER_PIN,on?BUZZER_ACTIVE_LEVEL:!BUZZER_ACTIVE_LEVEL);
#endif
}
void worker(void*){
  uint16_t ms;
  for(;;)if(xQueueReceive(pulses,&ms,portMAX_DELAY)==pdTRUE){
    output(true);vTaskDelay(pdMS_TO_TICKS(ms));output(false);vTaskDelay(pdMS_TO_TICKS(35));
  }
}
}
void buzzerBegin(){
#if BUZZER_PASSIVE
  ledcSetup(6,2400,8);ledcAttachPin(BUZZER_PIN,6);
#else
  pinMode(BUZZER_PIN,OUTPUT);
#endif
  output(false);
  pulses=xQueueCreate(4,sizeof(uint16_t));
  if(pulses&&xTaskCreate(worker,"buzzer",2048,nullptr,1,nullptr)!=pdPASS){vQueueDelete(pulses);pulses=nullptr;}
}
void buzzerPulse(uint16_t duration){if(pulses)xQueueSend(pulses,&duration,0);}
