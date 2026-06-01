idf_component_register(SRCS "esp_now_receiver.c"
                    INCLUDE_DIRS "include"
                    REQUIRES esp_wifi esp_netif nvs_flash common freertos)
