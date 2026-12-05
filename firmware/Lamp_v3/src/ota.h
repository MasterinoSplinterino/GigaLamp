#pragma once

#include <cstdint>
#include "cJSON.h"

// Called by the sync task, using only the address of the already paired hub.
void considerUpdate(const cJSON* offer, const char* syncUrl, const char* bearer, const char* lampId);
const char* updateStatus();
const char* updateAttempt();
void checkUpdateBoot(bool displayedHubFrame);
bool updateBootConfirmed();
