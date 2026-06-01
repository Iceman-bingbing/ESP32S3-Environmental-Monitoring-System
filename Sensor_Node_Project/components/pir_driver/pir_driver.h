#ifndef PIR_DRIVER_H
#define PIR_DRIVER_H

#include "esp_err.h"
#include "driver/gpio.h"

// Initialize PIR sensor on given GPIO with interrupt
esp_err_t pir_init(int gpio_num, gpio_isr_t isr_handler, void *args);

// Read current PIR state (1 = motion, 0 = no motion)
int pir_read_data(void);

#endif // PIR_DRIVER_H