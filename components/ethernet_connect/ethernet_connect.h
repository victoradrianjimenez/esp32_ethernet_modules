#include "esp_eth_driver.h"
#include "esp_event.h"

#define NETIF_KEY_ETH "ETH_DEF"
#define NETIF_PRIORITY_ETH  (192)  // priority of this interface to become a default (higher value -> higher priority)

/**
 * @brief Initialize Ethernet driver based on Espressif IoT Development Framework Configuration
 *
 * @return
 *          - ESP_OK on success
 *          - ESP_ERR_INVALID_ARG when passed invalid pointers
 *          - ESP_ERR_NO_MEM when there is no memory to allocate for Ethernet driver handles array
 *          - ESP_FAIL on any other failure
 */
esp_err_t eth_init();

/**
 * @brief De-initialize array of Ethernet drivers
 * @note The ethernet driver must be stopped prior calling this function.
 * @return
 *          - ESP_OK on success
 *          - ESP_ERR_INVALID_ARG when passed invalid pointers
 */
esp_err_t eth_deinit();

/**
 * @brief Inicia el driver Ethernet y configura los eventos principales.
 *
 * Esta función arranca la interfaz Ethernet y registra los bits de evento necesarios en el 
 * grupo de eventos principal para la sincronización con otras tareas.
 *
 * @param main_event_group Handle del grupo de eventos donde se controlan los bits de estado.
 * @param main_event_bits Bits de evento específicos que se utilizarán para señalización.
 * @return `esp_err_t` indicando el resultado de la operación
 */
esp_err_t eth_start(EventGroupHandle_t main_event_group, EventBits_t main_event_bits);
