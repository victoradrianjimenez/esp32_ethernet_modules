/*
 * main.c
 *
 *  Created on: 17 jun 2025
 *      Author: gitia
 */

#include "sdkconfig.h"
#include "ethernet_connect.h"
#include "do_iperf.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include <string.h>

/**
 * @enum app_process_bits_t
 * @brief Bit corresponiente a cada proceso en el registro de procesos inactivos.
 */
typedef enum {
    BIT_PROC_NONE = 0,
    BIT_PROC_ETH_STA_NET = 1,
    BIT_PROC_TEST_CONNECTION = 2,
} app_process_bits_t;

static const char* TAG = "main";

void app_main(void){
    EventGroupHandle_t procEventGroup = xEventGroupCreate();
    EventBits_t stopped_processes = BIT_PROC_ETH_STA_NET | BIT_PROC_TEST_CONNECTION;
    xEventGroupSetBits(procEventGroup, stopped_processes);

    ESP_LOGI(TAG, "Creating event loop...");
    if (esp_event_loop_create_default() != ESP_OK){
        ESP_LOGE(TAG, "Couldn't create event loop");
        esp_restart();
    }
    ESP_LOGI(TAG, "Initializing netif...");
    if (esp_netif_init() != ESP_OK){
        ESP_LOGE(TAG, "Couldn't initialize netif");
        esp_restart();
    }
    ESP_LOGI(TAG, "Initializing Ethernet...");
    if (eth_init() != ESP_OK){
        ESP_LOGE(TAG, "Couldn't initialize Ethernet");
        esp_restart();
    }
    ESP_LOGI(TAG, "Connecting Ethernet...");
    if (eth_start(procEventGroup, BIT_PROC_ETH_STA_NET) != ESP_OK){
        ESP_LOGE(TAG, "Couldn't connect Ethernet");
        esp_restart();
    }

    const esp_task_wdt_config_t conf = {.timeout_ms = 60000, .trigger_panic = true};
    esp_task_wdt_reconfigure(&conf);

    while (1) {
        stopped_processes = xEventGroupGetBits(procEventGroup);
        // si no todas las instancias de red están desconectadas
        if (!(stopped_processes & BIT_PROC_ETH_STA_NET) && (stopped_processes & BIT_PROC_TEST_CONNECTION)){
            ESP_LOGI(TAG, "Connection detected");
            ESP_LOGI(TAG, "Starting iperf...");
            esp_err_t ret = do_iperf("10.42.0.1", procEventGroup, BIT_PROC_TEST_CONNECTION, false);
            if (ret != ESP_OK){
                ESP_LOGE(TAG, "Couldn't start iperf: %d", ret);
                break;
            }
            stopped_processes = xEventGroupGetBits(procEventGroup);
        }
        // si todos los procesos habilitados están iniciados
        if (stopped_processes == 0){
            stopped_processes = xEventGroupWaitBits(
                procEventGroup, 
                BIT_PROC_ETH_STA_NET,
                pdFALSE, // Do not clear on exit
                pdFALSE, // Wait for any bit
                portMAX_DELAY // Wait until bit change
            );
        } 
        vTaskDelay(pdMS_TO_TICKS(1000)); // Evitar bucle ajustado
    }
    esp_restart();
}
