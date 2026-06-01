/*
 * SPDX-FileCopyrightText: 2010-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_system.h"
#include "esp_log.h"
#include "tft_lcd_driver.h"
#include "dfplayer_driver.h"
#include "common_structs.h"
#include "esp_now_receiver.h"

static const char *TAG = "main";

// Queue for sensor data updates
QueueHandle_t sensor_data_queue;

// Global sensor data for audio task
static sensor_data_t latest_data;
static uint32_t last_recv_time = 0;
static portMUX_TYPE data_mutex = portMUX_INITIALIZER_UNLOCKED;

// Track definitions
#define TRACK_SYSTEM_ONLINE 1
#define TRACK_CONNECTION_LOST 2
#define TRACK_CO2_WARN 3
#define TRACK_CO2_ALERT 4
#define TRACK_AIR_NORMAL 5
#define TRACK_COLD 6
#define TRACK_HOT 7
#define TRACK_HUMIDITY 8
#define TRACK_WELCOME 9

// State tracking for audio to avoid spam
typedef struct {
    bool co2_warned;
    bool co2_alerted;
    bool cold_warned;
    bool hot_warned;
    bool hum_warned;
    bool pir_triggered;
    uint32_t last_welcome_time;
    uint32_t last_temp_hum_warn_time;
} audio_state_t;

static void audio_assistant_task(void *pvParameters)
{
    audio_state_t state = {0};
    bool system_online_played = false;
    bool connection_lost_played = false;
    
    // Thresholds
    const int CO2_WARN = 1200;   // ppm (1200-1800 is poor air)
    const int CO2_ALERT = 1800;  // ppm (1800+ is bad)
    const float TEMP_COLD = 18.0;// C (below 18 is chilly)
    const float TEMP_HOT = 28.0; // C (above 28 is hot)
    const float HUM_HIGH = 70.0; // % (above 70% is uncomfortable)

    vTaskDelay(pdMS_TO_TICKS(2000)); // Wait for DFPlayer to init

    while (1) {
        sensor_data_t current_data;
        uint32_t current_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
        uint32_t data_age = 0;

        portENTER_CRITICAL(&data_mutex);
        current_data = latest_data;
        data_age = current_time - last_recv_time;
        portEXIT_CRITICAL(&data_mutex);

        if (!system_online_played) {
            dfplayer_play_track(TRACK_SYSTEM_ONLINE);
            system_online_played = true;
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        // Check connection
        if (data_age > 15000 && last_recv_time != 0) { // 15 seconds without data
            if (!connection_lost_played) {
                dfplayer_play_track(TRACK_CONNECTION_LOST);
                connection_lost_played = true;
            }
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        } else if (data_age <= 15000) {
            connection_lost_played = false; // Reset when connection recovers
        }

        // Welcome (PIR) - prioritize this, debounce 30 seconds
        if (current_data.pir == 1 && !state.pir_triggered) {
            if (current_time - state.last_welcome_time > 30000 || state.last_welcome_time == 0) {
                dfplayer_play_track(TRACK_WELCOME);
                state.last_welcome_time = current_time;
                state.pir_triggered = true;
                vTaskDelay(pdMS_TO_TICKS(4000)); // let it play
                continue; // skip other checks to avoid interrupting
            }
        } else if (current_data.pir == 0) {
            state.pir_triggered = false;
        }

        // CO2 Logic
        if (current_data.co2 >= CO2_ALERT) {
            if (!state.co2_alerted) {
                dfplayer_play_track(TRACK_CO2_ALERT);
                state.co2_alerted = true;
                state.co2_warned = true;
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
        } else if (current_data.co2 >= CO2_WARN) {
            if (!state.co2_warned) {
                dfplayer_play_track(TRACK_CO2_WARN);
                state.co2_warned = true;
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            state.co2_alerted = false; // reset alert if it drops below alert
        } else {
            if (state.co2_warned || state.co2_alerted) {
                // Recovered
                dfplayer_play_track(TRACK_AIR_NORMAL);
                state.co2_warned = false;
                state.co2_alerted = false;
                vTaskDelay(pdMS_TO_TICKS(4000));
                continue;
            }
        }

        // Temp and Humidity (debounce 1 hour to avoid annoying repeats, or just rely on hysteresis)
        // Here we use a 5-minute debounce for temperature/humidity warnings
        if (current_time - state.last_temp_hum_warn_time > 300000 || state.last_temp_hum_warn_time == 0) {
            bool warned = false;
            
            if (current_data.temperature <= TEMP_COLD && !state.cold_warned) {
                dfplayer_play_track(TRACK_COLD);
                state.cold_warned = true;
                warned = true;
            } else if (current_data.temperature >= TEMP_HOT && !state.hot_warned) {
                dfplayer_play_track(TRACK_HOT);
                state.hot_warned = true;
                warned = true;
            }
            
            // Reset temp states if recovered
            if (current_data.temperature > TEMP_COLD + 1.0) state.cold_warned = false;
            if (current_data.temperature < TEMP_HOT - 1.0) state.hot_warned = false;

            if (!warned && current_data.humidity >= HUM_HIGH && !state.hum_warned) {
                dfplayer_play_track(TRACK_HUMIDITY);
                state.hum_warned = true;
                warned = true;
            }
            if (current_data.humidity < HUM_HIGH - 5.0) state.hum_warned = false;

            if (warned) {
                state.last_temp_hum_warn_time = current_time;
                vTaskDelay(pdMS_TO_TICKS(5000));
            }
        }

        vTaskDelay(pdMS_TO_TICKS(1000)); // check every second
    }
}

// UI Elements
static lv_obj_t * temp_arc;
static lv_obj_t * temp_label;
static lv_obj_t * hum_arc;
static lv_obj_t * hum_label;
static lv_obj_t * co2_arc;
static lv_obj_t * co2_label;

// Function to create a beautiful sensor widget
static void create_sensor_widget(lv_obj_t * parent, const char * title, lv_color_t color, int x, int y, lv_obj_t ** arc_out, lv_obj_t ** label_out, int min_val, int max_val)
{
    // Container for the widget
    lv_obj_t * panel = lv_obj_create(parent);
    lv_obj_set_size(panel, 140, 160);
    lv_obj_align(panel, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_radius(panel, 15, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x2C3E50), 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    // Title label
    lv_obj_t * title_label = lv_label_create(panel);
    lv_label_set_text(title_label, title);
    lv_obj_set_style_text_color(title_label, lv_color_hex(0xBDC3C7), 0);
    lv_obj_align(title_label, LV_ALIGN_TOP_MID, 0, 0);

    // Arc (Dial)
    lv_obj_t * arc = lv_arc_create(panel);
    lv_obj_set_size(arc, 100, 100);

    lv_arc_set_rotation(arc, 135);
    lv_arc_set_bg_angles(arc, 0, 270);
    lv_arc_set_range(arc, min_val, max_val);
    lv_obj_align(arc, LV_ALIGN_CENTER, 0, 10);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x34495E), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 10, LV_PART_INDICATOR);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB); // Remove knob
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);

    // Value label in the center
    lv_obj_t * val_label = lv_label_create(panel);
    lv_label_set_text(val_label, "--");
    lv_obj_set_style_text_color(val_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(val_label, LV_ALIGN_CENTER, 0, 10);

    *arc_out = arc;
    *label_out = val_label;
}

static void audio_btn_event_cb(lv_event_t * e)
{
    static uint16_t track_num = 1;
    ESP_LOGI(TAG, "Audio button clicked. Playing track 10.");
    if (track_num > 12) {
        track_num = 1;
    }
    dfplayer_play_track(track_num++);
}

// Build the main UI
static void build_ui(void)
{
    lvgl_port_lock(0);

    lv_obj_t * scr = lv_disp_get_scr_act(tft_lcd_get_disp());
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1A252F), 0); // Dark background

    // Create 3 symmetric widgets for Temp, Hum, CO2
    // Screen is 480x320 landscape. Center is (0,0).
    // Left widget (Temp)
    create_sensor_widget(scr, "Temperature", lv_color_hex(0xE74C3C), -150, -10, &temp_arc, &temp_label, -10, 50);
    
    // Center widget (Humidity)
    create_sensor_widget(scr, "Humidity", lv_color_hex(0x3498DB), 0, -10, &hum_arc, &hum_label, 0, 100);
    
    // Right widget (CO2)
    create_sensor_widget(scr, "CO2 (ppm)", lv_color_hex(0x2ECC71), 150, -10, &co2_arc, &co2_label, 400, 2000);

    // Main Title
    lv_obj_t * main_title = lv_label_create(scr);
    lv_label_set_text(main_title, "Environmental Monitoring System");
    lv_obj_set_style_text_font(main_title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(main_title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(main_title, LV_ALIGN_TOP_MID, 0, 20);

    // Audio Test Button
    lv_obj_t * audio_btn = lv_btn_create(scr);
    lv_obj_align(audio_btn, LV_ALIGN_BOTTOM_MID, 0, -30);
    lv_obj_add_event_cb(audio_btn, audio_btn_event_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t * audio_label = lv_label_create(audio_btn);
    lv_label_set_text(audio_label, "Play Audio");
    lv_obj_center(audio_label);

    lvgl_port_unlock();
}

// Task to handle UI updates from queue
static void ui_update_task(void *pvParameters)
{
    sensor_data_t data;
    while (1) {
        // Wait for data
        if (xQueueReceive(sensor_data_queue, &data, portMAX_DELAY) == pdTRUE) {
            
            portENTER_CRITICAL(&data_mutex);
            latest_data = data;
            last_recv_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
            portEXIT_CRITICAL(&data_mutex);
            
            lvgl_port_lock(0);
            
            char buf[16];

            // Update Temp
            lv_arc_set_value(temp_arc, (int)data.temperature);
            
            // Dynamic color for Temperature
            lv_color_t temp_color;
            if (data.temperature < 18.0) {
                temp_color = lv_color_hex(0x3498DB); // Blue (Cold)
            } else if (data.temperature > 28.0) {
                temp_color = lv_color_hex(0xE74C3C); // Red (Hot)
            } else {
                temp_color = lv_color_hex(0x2ECC71); // Green (Normal)
            }
            lv_obj_set_style_arc_color(temp_arc, temp_color, LV_PART_INDICATOR);
            
            snprintf(buf, sizeof(buf), "%.1f°C", data.temperature);
            lv_obj_set_style_text_font(temp_label, &lv_font_montserrat_20, 0); 
            lv_label_set_text(temp_label, buf);
            
            // Update Hum
            lv_arc_set_value(hum_arc, (int)data.humidity);
            snprintf(buf, sizeof(buf), "%.1f%%", data.humidity);
            lv_obj_set_style_text_font(hum_label, &lv_font_montserrat_20, 0);
            lv_label_set_text(hum_label, buf);
            
            // Update CO2
            lv_arc_set_value(co2_arc, data.co2);
            
            // Dynamic color for CO2
            lv_color_t co2_color;
            if (data.co2 < 1200) {
                co2_color = lv_color_hex(0x2ECC71); // Green (Normal)
            } else if (data.co2 < 1800) {
                co2_color = lv_color_hex(0xF39C12); // Orange (Warn)
            } else {
                co2_color = lv_color_hex(0xE74C3C); // Red (Alert)
            }
            lv_obj_set_style_arc_color(co2_arc, co2_color, LV_PART_INDICATOR);
            
            lv_label_set_text_fmt(co2_label, "%d", data.co2);
            lv_obj_set_style_text_font(co2_label, &lv_font_montserrat_20, 0);

            // Re-align labels just in case width changed
            lv_obj_align(temp_label, LV_ALIGN_CENTER, 0, 10);
            lv_obj_align(hum_label, LV_ALIGN_CENTER, 0, 10);
            lv_obj_align(co2_label, LV_ALIGN_CENTER, 0, 10);

            lvgl_port_unlock();
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Starting Control Node...");

    esp_err_t ret = tft_lcd_init();
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "LCD and LVGL initialized successfully");
        
        // Initialize DFPlayer Mini
        dfplayer_init();
        dfplayer_set_volume(20);
        
        // Initialize ESP-NOW Receiver
        esp_now_receiver_init();

        // Create Queue
        sensor_data_queue = xQueueCreate(5, sizeof(sensor_data_t));

        // Build static UI
        build_ui();

        // Create tasks (Core 1 for UI, Core 0 for Audio/Logic)
        xTaskCreatePinnedToCore(ui_update_task, "ui_update", 4096, NULL, 5, NULL, 1);
        xTaskCreatePinnedToCore(audio_assistant_task, "audio_task", 4096, NULL, 4, NULL, 0);
        
    } else {
        ESP_LOGE(TAG, "LCD initialization failed");
    }

    // Main task can just wait, as LVGL timer is handled by esp_lvgl_port internally
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
