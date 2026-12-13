#pragma once

#include <stdbool.h>

void serviceModeEntryInit(void);
void serviceModeStart(void);
bool serviceModeRequested(void);
void serviceModeRequest(void);
