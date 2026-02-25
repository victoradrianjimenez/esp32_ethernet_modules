#include "ethernet_connect.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_mac.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
#include "esp_netif.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static esp_eth_handle_t eth_handle = NULL;
static esp_netif_t *eth_netif = NULL;
static esp_eth_netif_glue_handle_t eth_netif_glue;
static EventGroupHandle_t procEventGroup = NULL;
static EventBits_t procEventBitsDisconnect = 0;

static const char *TAG = "eth_connect";

#if CONFIG_USE_SPI_ETHERNET

#include "driver/spi_master.h"

typedef struct {
    uint8_t spi_cs_gpio;
    int8_t int_gpio;
    uint32_t polling_ms;
    int8_t phy_reset_gpio;
    uint8_t phy_addr;
    uint8_t *mac_addr;
 } spi_eth_module_config_t;

static bool gpio_isr_svc_init_by_eth = false; // indicates that we initialized the GPIO ISR service

/**
 * @brief SPI bus initialization (to be used by Ethernet SPI modules)
 *
 * @return ESP_OK on success
 */
static esp_err_t spi_bus_init(void){
    esp_err_t ret = ESP_OK;

#if (CONFIG_ETH_SPI_INT_GPIO >= 0)
    // Install GPIO ISR handler to be able to service SPI Eth modules interrupts
    ret = gpio_install_isr_service(0);
    if (ret == ESP_OK) {
        gpio_isr_svc_init_by_eth = true;
    } else if (ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "GPIO ISR handler has been already installed");
        ret = ESP_OK; // ISR handler has been already installed so no issues
    } else {
        ESP_LOGE(TAG, "GPIO ISR handler install failed");
        goto err;
    }
#endif

    // Init SPI bus
    spi_bus_config_t buscfg = {
        .miso_io_num = CONFIG_ETH_SPI_MISO_GPIO,
        .mosi_io_num = CONFIG_ETH_SPI_MOSI_GPIO,
        .sclk_io_num = CONFIG_ETH_SPI_SCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(CONFIG_ETH_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO),
    					 TAG, "SPI host #%d init failed. Error: %s", CONFIG_ETH_SPI_HOST, esp_err_to_name(ret));

err:
    return ret;
}

/**
 * @brief Ethernet SPI modules initialization
 *
 * @param[out] mac_out optionally returns Ethernet MAC object
 * @param[out] phy_out optionally returns Ethernet PHY object
 * @return esp_eth_handle_t if init succeeded, NULL if init failed
 */
static esp_eth_handle_t eth_init_spi(esp_eth_mac_t **mac_out, esp_eth_phy_t **phy_out){    
    esp_eth_handle_t ret = NULL;

    // The SPI Ethernet module(s) might not have a burned factory MAC address, hence use manually configured address(es).
    // In this example, Locally Administered MAC address derived from ESP32x base MAC address is used.
    // Note that Locally Administered OUI range should be used only when testing on a LAN under your control!
    uint8_t base_mac_addr[ETH_ADDR_LEN];
    ESP_RETURN_ON_FALSE(ESP_OK == esp_base_mac_addr_get(base_mac_addr), NULL, TAG, "get EFUSE MAC failed");
    uint8_t local_mac_1[ETH_ADDR_LEN];
    esp_err_t err = esp_derive_local_mac(local_mac_1, base_mac_addr);

    // Init common MAC and PHY configs to default
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();

    // Update PHY config based on board specific configuration
    phy_config.phy_addr = CONFIG_ETH_SPI_PHY_ADDR;
    phy_config.reset_gpio_num = CONFIG_ETH_SPI_PHY_RST_GPIO;

    // Configure SPI interface for specific SPI module
    spi_device_interface_config_t spi_devcfg = {
        .mode = 0,
        .clock_speed_hz = CONFIG_ETH_SPI_CLOCK_MHZ * 1000 * 1000,
        .queue_size = 20,
        .spics_io_num = CONFIG_ETH_SPI_CS_GPIO
    };
    // Init vendor specific MAC config to default, and create new SPI Ethernet MAC instance
    // and new PHY instance based on board configuration
#if CONFIG_USE_KSZ8851SNL
    eth_ksz8851snl_config_t ksz8851snl_config = ETH_KSZ8851SNL_DEFAULT_CONFIG(CONFIG_ETH_SPI_HOST, &spi_devcfg);
    ksz8851snl_config.int_gpio_num = CONFIG_ETH_SPI_INT_GPIO;
    ksz8851snl_config.poll_period_ms = CONFIG_ETH_SPI_POLLING_MS;
    esp_eth_mac_t *mac = esp_eth_mac_new_ksz8851snl(&ksz8851snl_config, &mac_config);
    esp_eth_phy_t *phy = esp_eth_phy_new_ksz8851snl(&phy_config);
#elif CONFIG_USE_DM9051
    eth_dm9051_config_t dm9051_config = ETH_DM9051_DEFAULT_CONFIG(CONFIG_ETH_SPI_HOST, &spi_devcfg);
    dm9051_config.int_gpio_num = CONFIG_ETH_SPI_INT_GPIO;
    dm9051_config.poll_period_ms = CONFIG_ETH_SPI_POLLING_MS;
    esp_eth_mac_t *mac = esp_eth_mac_new_dm9051(&dm9051_config, &mac_config);
    esp_eth_phy_t *phy = esp_eth_phy_new_dm9051(&phy_config);
#elif CONFIG_USE_W5500
    eth_w5500_config_t w5500_config = ETH_W5500_DEFAULT_CONFIG(CONFIG_ETH_SPI_HOST, &spi_devcfg);
    w5500_config.int_gpio_num = CONFIG_ETH_SPI_INT_GPIO;
    w5500_config.poll_period_ms = CONFIG_ETH_SPI_POLLING_MS;
    esp_eth_mac_t *mac = esp_eth_mac_new_w5500(&w5500_config, &mac_config);
    esp_eth_phy_t *phy = esp_eth_phy_new_w5500(&phy_config);
#endif //CONFIG_USE_W5500
    // Init Ethernet driver to default and install it
    esp_eth_handle_t eth_handle = NULL;
    esp_eth_config_t eth_config_spi = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_GOTO_ON_FALSE(esp_eth_driver_install(&eth_config_spi, &eth_handle) == ESP_OK, NULL, err, TAG, "SPI Ethernet driver install failed");

    // The SPI Ethernet module might not have a burned factory MAC address, we can set it manually.
    if (err == ESP_OK) {
        ESP_GOTO_ON_FALSE(esp_eth_ioctl(eth_handle, ETH_CMD_S_MAC_ADDR, local_mac_1) == ESP_OK,
                                        NULL, err, TAG, "SPI Ethernet MAC address config failed");
    }

    if (mac_out != NULL) {
        *mac_out = mac;
    }
    if (phy_out != NULL) {
        *phy_out = phy;
    }
    return eth_handle;
err:
    if (eth_handle != NULL) {
        esp_eth_driver_uninstall(eth_handle);
    }
    if (mac != NULL) {
        mac->del(mac);
    }
    if (phy != NULL) {
        phy->del(phy);
    }
    return ret;
}
#endif // CONFIG_USE_SPI_ETHERNET


#if CONFIG_USE_INTERNAL_ETHERNET
/**
 * @brief Internal ESP32 Ethernet initialization
 *
 * @param[out] mac_out optionally returns Ethernet MAC object
 * @param[out] phy_out optionally returns Ethernet PHY object
 * @return esp_eth_handle_t if init succeeded, NULL if init failed
 */
static esp_eth_handle_t eth_init_internal(esp_eth_mac_t **mac_out, esp_eth_phy_t **phy_out){
    esp_eth_handle_t ret = NULL;

    // Init common MAC and PHY configs to default
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();

    //mac_config.rx_task_stack_size = 8192;
    //mac_config.rx_task_prio = 18;

    // Update PHY config based on board specific configuration
    phy_config.phy_addr = CONFIG_ETH_PHY_ADDR;
    phy_config.reset_gpio_num = CONFIG_ETH_PHY_RST_GPIO;
    // Init vendor specific MAC config to default
    eth_esp32_emac_config_t esp32_emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    // Update vendor specific MAC config based on board configuration
    esp32_emac_config.smi_gpio.mdc_num = CONFIG_ETH_MDC_GPIO;
    esp32_emac_config.smi_gpio.mdio_num = CONFIG_ETH_MDIO_GPIO;

#if CONFIG_USE_SPI_ETHERNET
    // The DMA is shared resource between EMAC and the SPI. Therefore, adjust
    // EMAC DMA burst length when SPI Ethernet is used along with EMAC.
    esp32_emac_config.dma_burst_len = ETH_DMA_BURST_LEN_4;
#endif // CONFIG_USE_SPI_ETHERNET
    // Create new ESP32 Ethernet MAC instance
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&esp32_emac_config, &mac_config);
    // Create new PHY instance based on board configuration
#if CONFIG_ETH_PHY_GENERIC
    esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_config);
#elif CONFIG_ETH_PHY_IP101
    esp_eth_phy_t *phy = esp_eth_phy_new_ip101(&phy_config);
#elif CONFIG_ETH_PHY_RTL8201
    esp_eth_phy_t *phy = esp_eth_phy_new_rtl8201(&phy_config);
#elif CONFIG_ETH_PHY_LAN87XX
    esp_eth_phy_t *phy = esp_eth_phy_new_lan87xx(&phy_config);
#elif CONFIG_ETH_PHY_DP83848
    esp_eth_phy_t *phy = esp_eth_phy_new_dp83848(&phy_config);
#elif CONFIG_ETH_PHY_KSZ80XX
    esp_eth_phy_t *phy = esp_eth_phy_new_ksz80xx(&phy_config);
#endif
    // Init Ethernet driver to default and install it
    esp_eth_handle_t eth_handle = NULL;

    esp_eth_config_t config = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_GOTO_ON_FALSE(esp_eth_driver_install(&config, &eth_handle) == ESP_OK, NULL,
                        err, TAG, "Ethernet driver install failed");

    if (mac_out != NULL) {
        *mac_out = mac;
    }
    if (phy_out != NULL) {
        *phy_out = phy;
    }
    return eth_handle;
err:
    if (eth_handle != NULL) {
        esp_eth_driver_uninstall(eth_handle);
    }
    if (mac != NULL) {
        mac->del(mac);
    }
    if (phy != NULL) {
        phy->del(phy);
    }
    return ret;
}
#endif // CONFIG_USE_INTERNAL_ETHERNET


esp_err_t eth_init(){
    if (eth_handle != NULL){
        ESP_LOGW(TAG, "The Ethernet driver is already initialized.");
        return ESP_OK;
    }

#if CONFIG_USE_INTERNAL_ETHERNET
    eth_handle = eth_init_internal(NULL, NULL);
    ESP_RETURN_ON_FALSE(eth_handle, ESP_FAIL, TAG, "internal Ethernet init failed");
#elif CONFIG_USE_SPI_ETHERNET
    ESP_RETURN_ON_ERROR(spi_bus_init(), TAG, "SPI bus init failed");
    eth_handle = eth_init_spi(NULL, NULL);
    ESP_RETURN_ON_FALSE(eth_handle, ESP_FAIL, TAG, "SPI Ethernet init failed");
#else
    ESP_LOGE(TAG, "Ethernet option not configured");
    return ESP_FAIL;
#endif

    return ESP_OK;
}

esp_err_t eth_deinit(){
    if (eth_handle == NULL){
        ESP_LOGW(TAG, "The Ethernet driver is already deinitialized.");
        return ESP_OK;
    }
    esp_eth_mac_t *mac = NULL;
    esp_eth_phy_t *phy = NULL;
    esp_eth_get_mac_instance(eth_handle, &mac);
    esp_eth_get_phy_instance(eth_handle, &phy);
    ESP_RETURN_ON_ERROR(esp_eth_driver_uninstall(eth_handle), TAG, "Ethernet %p uninstall failed", eth_handle);
    eth_handle = NULL;
    if (mac != NULL) {
        mac->del(mac);
    }
    if (phy != NULL) {
        phy->del(phy);
    }

#if CONFIG_USE_SPI_ETHERNET
    spi_bus_free(CONFIG_ETH_SPI_HOST);
#if (CONFIG_ETH_SPI_INT_GPIO >= 0)
    // We installed the GPIO ISR service so let's uninstall it too.
    // BE CAREFUL HERE though since the service might be used by other functionality!
    if (gpio_isr_svc_init_by_eth) {
        ESP_LOGW(TAG, "uninstalling GPIO ISR service!");
        gpio_uninstall_isr_service();
    }
#endif
#endif //CONFIG_USE_SPI_ETHERNET

    return ESP_OK;
}

/** Event handler for Ethernet events */
static void eth_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data){
    uint8_t mac_addr[6] = {0};
    /* we can get the ethernet driver handle from event data */
    esp_eth_handle_t eth_handle = *(esp_eth_handle_t *)event_data;

    switch (event_id) {
    case ETHERNET_EVENT_CONNECTED:
        esp_eth_ioctl(eth_handle, ETH_CMD_G_MAC_ADDR, mac_addr);
        ESP_LOGI(TAG, "Ethernet Link Up");
        ESP_LOGI(TAG, "Ethernet HW Addr %02x:%02x:%02x:%02x:%02x:%02x",
                 mac_addr[0], mac_addr[1], mac_addr[2], mac_addr[3], mac_addr[4], mac_addr[5]);
        eth_speed_t speed;
        eth_duplex_t duplex;
        uint32_t phy_address;
        bool auto_neg;
        esp_eth_ioctl(eth_handle, ETH_CMD_G_SPEED, &speed);
        esp_eth_ioctl(eth_handle, ETH_CMD_G_DUPLEX_MODE, &duplex);
        esp_eth_ioctl(eth_handle, ETH_CMD_G_PHY_ADDR, &phy_address);
        esp_eth_ioctl(eth_handle, ETH_CMD_G_AUTONEGO, &auto_neg);
        
        ESP_LOGI(TAG, "Phy address: %u, Auto negotiation: %s, Speed: %d Mbps, Duplex: %s",
                (unsigned int) phy_address,
                (auto_neg) ? "True" : "False",
                (speed == ETH_SPEED_10M) ? 10 : 100,
                (duplex == ETH_DUPLEX_HALF) ? "Half" : "Full");
        break;
    case ETHERNET_EVENT_DISCONNECTED:
        xEventGroupSetBits(procEventGroup, procEventBitsDisconnect);
        ESP_LOGI(TAG, "Ethernet Link Down");
        break;
    case ETHERNET_EVENT_START:
        ESP_LOGI(TAG, "Ethernet Started");
        break;
    case ETHERNET_EVENT_STOP:
        ESP_LOGI(TAG, "Ethernet Stopped");
        break;
    default:
        break;
    }
}

/** Event handler for IP_EVENT_ETH_GOT_IP */
static void got_ip_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data){
    ip_event_got_ip_t *event = (ip_event_got_ip_t *) event_data;
    const esp_netif_ip_info_t *ip_info = &event->ip_info;
    esp_netif_dns_info_t dns;

    ESP_LOGI(TAG, "Ethernet Got IPv4 Address");
    ESP_LOGI(TAG, "Eth Interface: %s", esp_netif_get_ifkey(event->esp_netif));
    ESP_LOGI(TAG, "Eth IP: " IPSTR, IP2STR(&ip_info->ip));
    ESP_LOGI(TAG, "Eth MASK: " IPSTR, IP2STR(&ip_info->netmask));
    ESP_LOGI(TAG, "Eth GW: " IPSTR, IP2STR(&ip_info->gw));
    esp_netif_get_dns_info(event->esp_netif, ESP_NETIF_DNS_MAIN, &dns);
    ESP_LOGI(TAG, "Eth DNS 1: " IPSTR, IP2STR(&dns.ip.u_addr.ip4));
    esp_netif_get_dns_info(event->esp_netif, ESP_NETIF_DNS_BACKUP, &dns);
    ESP_LOGI(TAG, "Eth DNS 2: " IPSTR, IP2STR(&dns.ip.u_addr.ip4));

    xEventGroupClearBits(procEventGroup, procEventBitsDisconnect);
}

esp_err_t eth_start(EventGroupHandle_t main_event_group, EventBits_t main_event_bits){
	if(eth_handle == NULL){
		ESP_LOGE(TAG, "Ethernet driver is not initialized");
		return ESP_FAIL;
	}
    if (eth_netif != NULL){
        ESP_LOGE(TAG, "Ethernet is already started");
		return ESP_OK;
    }
	if(main_event_group == NULL){
		ESP_LOGE(TAG, "Events group not initialized");
		return ESP_FAIL;
	}
    procEventGroup = main_event_group;
    procEventBitsDisconnect = main_event_bits;

    // Use ESP_NETIF_DEFAULT_ETH when just one Ethernet interface is used and you don't need to modify
    // default esp-netif configuration parameters.
    esp_netif_inherent_config_t esp_netif_eth_config = ESP_NETIF_INHERENT_DEFAULT_ETH();
    esp_netif_eth_config.if_key = NETIF_KEY_ETH;
    esp_netif_eth_config.route_prio = NETIF_PRIORITY_ETH;

    esp_netif_config_t cfg = {
        .base = (const esp_netif_inherent_config_t*) &esp_netif_eth_config,
        .driver = NULL,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH
    };
    
    eth_netif = esp_netif_new(&cfg);
    eth_netif_glue = esp_eth_new_netif_glue(eth_handle);
    // Attach Ethernet driver to TCP/IP stack
    ESP_ERROR_CHECK(esp_netif_attach(eth_netif, eth_netif_glue));

    // Register user defined event handlers
    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &got_ip_event_handler, NULL));

    // Start Ethernet driver state machine
    ESP_ERROR_CHECK(esp_eth_start(eth_handle));
    return ESP_OK;
}

esp_err_t eth_stop(void){
	if(eth_handle == NULL){
		ESP_LOGE(TAG, "Ethernet driver is not initialized");
		return ESP_FAIL;
	}
    if (eth_netif == NULL){
        ESP_LOGE(TAG, "Ethernet is already stopped");
		return ESP_OK;
    }
    // Stop Ethernet driver state machine and destroy netif
    ESP_ERROR_CHECK(esp_eth_stop(eth_handle));
    ESP_ERROR_CHECK(esp_eth_del_netif_glue(eth_netif_glue));
    esp_netif_destroy(eth_netif);
    esp_netif_deinit();
    eth_netif = NULL;
    ESP_ERROR_CHECK(esp_event_handler_unregister(IP_EVENT, IP_EVENT_ETH_GOT_IP, got_ip_event_handler));
    ESP_ERROR_CHECK(esp_event_handler_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, eth_event_handler));
    ESP_ERROR_CHECK(esp_event_loop_delete_default());

    xEventGroupSetBits(procEventGroup, procEventBitsDisconnect);
    return ESP_OK;
}
