#include "do_iperf.h"
#include "iperf.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"

static EventBits_t procEventBits = 0;
static EventGroupHandle_t procEventGroup = NULL;
static const char* TAG = "do_iperf";

static void iperf_hook(iperf_traffic_type_t type, iperf_status_t status){
    if (status == IPERF_STOPPED){
        ESP_LOGW(TAG, "iperf stops");
        vTaskDelay(5000 / portTICK_PERIOD_MS);
        xEventGroupSetBits(procEventGroup, procEventBits);
    }
}

esp_err_t do_iperf(const char* dest_ip, EventGroupHandle_t main_event_group, EventBits_t main_event_bits, bool tcp){
    procEventBits = main_event_bits;
	if(!main_event_group){
		ESP_LOGE(TAG, "Events group not initialized");
		return ESP_FAIL;
	}
    procEventGroup = main_event_group;
    iperf_cfg_t  iperf_cfg = {
        .flag = IPERF_FLAG_CLIENT | (tcp ? IPERF_FLAG_TCP : IPERF_FLAG_UDP),
        .destination_ip4 = inet_addr(dest_ip),
        .type = IPERF_IP_TYPE_IPV4,
        .format = MBITS_PER_SEC,
        .dport = IPERF_DEFAULT_PORT,
        .interval = IPERF_DEFAULT_INTERVAL,
        .time = IPERF_DEFAULT_TIME,
        .len_send_buf = (tcp ? IPERF_DEFAULT_TCP_TX_LEN : 1400),
        .bw_lim = 10 * 1024 * 1024   // 10 Mbps  IPERF_DEFAULT_NO_BW_LIMIT
    };
    iperf_register_hook_func(iperf_hook);
    esp_err_t ret = iperf_start(&iperf_cfg);
    if (ret == ESP_OK){
        xEventGroupClearBits(procEventGroup, procEventBits);
    }
    return ret;
}