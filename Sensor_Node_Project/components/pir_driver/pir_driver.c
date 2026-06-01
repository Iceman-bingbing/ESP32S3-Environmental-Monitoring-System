#include "pir_driver.h"
#include "esp_log.h"

static const char *TAG = "pir_driver";
static int pir_gpio_pin = -1;

esp_err_t pir_init(int gpio_num, gpio_isr_t isr_handler, void *args)
{
    pir_gpio_pin = gpio_num;

    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_POSEDGE, // Trigger on rising edge (motion detected)
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << pir_gpio_pin),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE
    };

    esp_err_t err = gpio_config(&io_conf);
    if (err != ESP_OK) return err;

    // Install GPIO ISR service if not already installed (flags usually 0)
    gpio_install_isr_service(0);
    
    // Hook ISR handler
    err = gpio_isr_handler_add(pir_gpio_pin, isr_handler, args);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "PIR initialized with interrupt on GPIO %d", pir_gpio_pin);
    } else {
        ESP_LOGE(TAG, "Failed to add PIR ISR handler");
    }
    
    return err;
}

int pir_read_data(void)
{
    if (pir_gpio_pin < 0) {
        return 0;
    }
    return gpio_get_level(pir_gpio_pin);
}