#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

esp_err_t do_iperf(const char* dest_ip, EventGroupHandle_t main_event_group, EventBits_t main_event_bits, bool tcp);
