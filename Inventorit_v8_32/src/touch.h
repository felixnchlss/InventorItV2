#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
void touchBegin(TFT_eSPI &display);
bool touchCalibrated();
bool touchCalibrating();
void touchStartCalibration();
void touchCancelCalibration();
bool touchCalibrationTick();
bool touchTap(int &x, int &y);
void touchInvalidateContact();
