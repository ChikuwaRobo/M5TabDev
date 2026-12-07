#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t tabpad_bulk_start(void);
esp_err_t tabpad_bulk_init_diagnostics(void);
bool tabpad_bulk_update_active(void);
void tabpad_bulk_ota_stage(uint8_t stage);
void tabpad_bulk_set_controller(uint8_t kind);
