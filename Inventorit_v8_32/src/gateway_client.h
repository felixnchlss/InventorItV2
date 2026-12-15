#pragma once
#include <Arduino.h>
#include "device.h"
#define INVENTORIT_GATEWAY_API_VERSION 9
void Gateway_Init();
void Gateway_Poll(bool force=false);
bool Gateway_Ready();
String FB_GetNIM(String uid);
bool FB_GetStudent(String nim,String& name,bool& isCheckedIn);
bool FB_SetAttendance(String nim,bool isCheckIn,int purpose,String dateStr);
String FB_LastStudentError();
void FB_DiagnoseCardKeys(String uid);
enum HandheldCommitResult { HC_SAVED, HC_REJECTED, HC_UNCERTAIN };
bool FB_ReadHandheld(const String& barcode,HandheldTool& item,String& error);
HandheldCommitResult FB_CommitHandheld(const HandheldTool* items,int count,const String& nim,const String& studentName,const String& batchId,String& error);
bool FB_VerifyHandheld(const String& batchId,String& error);
HandheldCommitResult FB_CommitReturnHandheld(const HandheldTool* items,int count,const String& batchId,String& error);
bool Gateway_PrinterName(const String& id,String& name);
bool Gateway_PrinterLog(const PrinterTestSession& data,String& error);
