#pragma once

#include "scenes.h"

#include <string_view>

#include "esp_err.h"

struct WebStatus {
    lamp::Effect effect;
    lamp::MatrixSize matrixSize;
    uint32_t remainingMs;
    uint8_t brightness;
    uint32_t color = lamp::kDefaultColor;
    unsigned ledEstimateMa = 0;
    uint32_t framesShown = 0;
};

struct WebControl {
    const char* (*command)(std::string_view);
    WebStatus (*status)();
};

esp_err_t startWebPanel(WebControl& control);
void printWebPanelInfo();
