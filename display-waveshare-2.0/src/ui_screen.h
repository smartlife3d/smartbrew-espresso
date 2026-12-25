#pragma once

#include <lvgl.h>
#include "network_client.h"

void createEspressoUi();
void updateEspressoUiTelemetry(const TelemetryData& data);
void updateEspressoUiControllerScan(const ControllerScanState& scan);
bool hostModalVisible();
