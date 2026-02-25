idf_component_register(SRCS "ethernet_connect.c"
                       REQUIRES esp_netif esp_driver_gpio esp_eth
                       INCLUDE_DIRS ".")