#pragma once
#include <Arduino.h>
#include "lh_app.h"

extern lh::App app;
extern SemaphoreHandle_t appLock;
struct Lock {
  Lock() { xSemaphoreTake(appLock, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(appLock); }
};

void netBegin();  // Wi-Fi and phone app
void netLoop();
bool netReady();  // web server is up, so a bad update could still be replaced
