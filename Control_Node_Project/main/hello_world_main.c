/*
 * SPDX-FileCopyrightText: 2010-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <stdio.h>
#include <inttypes.h>
#include <stdbool.h>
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

// Thresholds and hysteresis bands used by the audio assistant.
#define CO2_WARN_ENTER 1200
#define CO2_NORMAL_CLEAR 1200
#define CO2_ALERT_ENTER 1800
#define CO2_ALERT_CLEAR 1700

#define TEMP_COLD_ENTER 18.0f
#define TEMP_COLD_CLEAR 19.0f
#define TEMP_HOT_ENTER 28.0f
#define TEMP_HOT_CLEAR 27.0f

#define HUM_HIGH_ENTER 70.0f
#define HUM_HIGH_CLEAR 65.0f

#define ALERT_CONFIRM_MS 15000U
#define TEMP_HUM_VOICE_COOLDOWN_MS 600000U

typedef enum {
    CO2_STATE_NORMAL = 0,
    CO2_STATE_WARN,
    CO2_STATE_ALERT,
    CO2_STATE_RECOVERING,
} co2_audio_state_t;

typedef enum {
    TEMP_STATE_NORMAL = 0,
    TEMP_STATE_COLD,
    TEMP_STATE_HOT,
} temp_audio_state_t;

typedef enum {
    HUM_STATE_NORMAL = 0,
    HUM_STATE_HIGH,
} hum_audio_state_t;

// State tracking for audio to avoid repeated threshold-edge announcements.
typedef struct {
    co2_audio_state_t co2_state;
    uint8_t co2_candidate;
    uint32_t co2_candidate_since;

    temp_audio_state_t temp_state;
    uint8_t temp_candidate;
    uint32_t temp_candidate_since;

    hum_audio_state_t hum_state;
    uint8_t hum_candidate;
    uint32_t hum_candidate_since;

    bool pir_triggered;
    uint32_t last_welcome_time;
    uint32_t last_temp_voice_time;
    uint32_t last_hum_voice_time;
    uint32_t last_processed_recv_time;
} audio_state_t;

static bool cooldown_elapsed(uint32_t current_time, uint32_t last_time, uint32_t cooldown_ms)
{
    return last_time == 0 || (current_time - last_time) >= cooldown_ms;
}

static bool candidate_confirmed(uint8_t target_state,
                                uint8_t current_state,
                                uint8_t *candidate_state,
                                uint32_t *candidate_since,
                                uint32_t current_time)
{
    if (target_state == current_state) {
        *candidate_state = current_state;
        *candidate_since = current_time;
        return false;
    }

    if (*candidate_state != target_state) {
        *candidate_state = target_state;
        *candidate_since = current_time;
        return false;
    }

    return (current_time - *candidate_since) >= ALERT_CONFIRM_MS;
}

static co2_audio_state_t next_co2_state(co2_audio_state_t current_state, int co2)
{
    switch (current_state) {
    case CO2_STATE_ALERT:
        if (co2 >= CO2_ALERT_CLEAR) {
            return CO2_STATE_ALERT;
        }
        return co2 > CO2_NORMAL_CLEAR ? CO2_STATE_RECOVERING : CO2_STATE_NORMAL;

    case CO2_STATE_RECOVERING:
        if (co2 >= CO2_ALERT_ENTER) {
            return CO2_STATE_ALERT;
        }
        return co2 <= CO2_NORMAL_CLEAR ? CO2_STATE_NORMAL : CO2_STATE_RECOVERING;

    case CO2_STATE_WARN:
        if (co2 >= CO2_ALERT_ENTER) {
            return CO2_STATE_ALERT;
        }
        return co2 <= CO2_NORMAL_CLEAR ? CO2_STATE_NORMAL : CO2_STATE_WARN;

    case CO2_STATE_NORMAL:
    default:
        if (co2 >= CO2_ALERT_ENTER) {
            return CO2_STATE_ALERT;
        }
        return co2 > CO2_WARN_ENTER ? CO2_STATE_WARN : CO2_STATE_NORMAL;
    }
}

static temp_audio_state_t next_temp_state(temp_audio_state_t current_state, float temperature)
{
    switch (current_state) {
    case TEMP_STATE_COLD:
        if (temperature <= TEMP_COLD_CLEAR) {
            return TEMP_STATE_COLD;
        }
        return temperature >= TEMP_HOT_ENTER ? TEMP_STATE_HOT : TEMP_STATE_NORMAL;

    case TEMP_STATE_HOT:
        if (temperature >= TEMP_HOT_CLEAR) {
            return TEMP_STATE_HOT;
        }
        return temperature <= TEMP_COLD_ENTER ? TEMP_STATE_COLD : TEMP_STATE_NORMAL;

    case TEMP_STATE_NORMAL:
    default:
        if (temperature <= TEMP_COLD_ENTER) {
            return TEMP_STATE_COLD;
        }
        return temperature >= TEMP_HOT_ENTER ? TEMP_STATE_HOT : TEMP_STATE_NORMAL;
    }
}

static hum_audio_state_t next_hum_state(hum_audio_state_t current_state, float humidity)
{
    if (current_state == HUM_STATE_HIGH) {
        return humidity >= HUM_HIGH_CLEAR ? HUM_STATE_HIGH : HUM_STATE_NORMAL;
    }

    return humidity >= HUM_HIGH_ENTER ? HUM_STATE_HIGH : HUM_STATE_NORMAL;
}

static uint16_t update_co2_audio_state(audio_state_t *state, int co2, uint32_t current_time)
{
    co2_audio_state_t target = next_co2_state(state->co2_state, co2);

    if (!candidate_confirmed((uint8_t)target,
                             (uint8_t)state->co2_state,
                             &state->co2_candidate,
                             &state->co2_candidate_since,
                             current_time)) {
        return 0;
    }

    state->co2_state = target;
    state->co2_candidate = target;
    state->co2_candidate_since = current_time;

    switch (target) {
    case CO2_STATE_ALERT:
        return TRACK_CO2_ALERT;
    case CO2_STATE_WARN:
        return TRACK_CO2_WARN;
    case CO2_STATE_RECOVERING:
        return 0;
    case CO2_STATE_NORMAL:
    default:
        return TRACK_AIR_NORMAL;
    }
}

static uint16_t update_temp_audio_state(audio_state_t *state, float temperature, uint32_t current_time)
{
    temp_audio_state_t target = next_temp_state(state->temp_state, temperature);

    if (!candidate_confirmed((uint8_t)target,
                             (uint8_t)state->temp_state,
                             &state->temp_candidate,
                             &state->temp_candidate_since,
                             current_time)) {
        return 0;
    }

    state->temp_state = target;
    state->temp_candidate = target;
    state->temp_candidate_since = current_time;

    if (target == TEMP_STATE_COLD && cooldown_elapsed(current_time, state->last_temp_voice_time, TEMP_HUM_VOICE_COOLDOWN_MS)) {
        state->last_temp_voice_time = current_time;
        return TRACK_COLD;
    }

    if (target == TEMP_STATE_HOT && cooldown_elapsed(current_time, state->last_temp_voice_time, TEMP_HUM_VOICE_COOLDOWN_MS)) {
        state->last_temp_voice_time = current_time;
        return TRACK_HOT;
    }

    return 0;
}

static uint16_t update_humidity_audio_state(audio_state_t *state, float humidity, uint32_t current_time)
{
    hum_audio_state_t target = next_hum_state(state->hum_state, humidity);

    if (!candidate_confirmed((uint8_t)target,
                             (uint8_t)state->hum_state,
                             &state->hum_candidate,
                             &state->hum_candidate_since,
                             current_time)) {
        return 0;
    }

    state->hum_state = target;
    state->hum_candidate = target;
    state->hum_candidate_since = current_time;

    if (target == HUM_STATE_HIGH && cooldown_elapsed(current_time, state->last_hum_voice_time, TEMP_HUM_VOICE_COOLDOWN_MS)) {
        state->last_hum_voice_time = current_time;
        return TRACK_HUMIDITY;
    }

    return 0;
}

static void audio_assistant_task(void *pvParameters)
{
    audio_state_t state = {0};
    bool system_online_played = false;
    bool connection_lost_played = false;

    vTaskDelay(pdMS_TO_TICKS(2000)); // Wait for DFPlayer to init

    while (1) {
        sensor_data_t current_data;
        uint32_t current_time = pdTICKS_TO_MS(xTaskGetTickCount());
        uint32_t data_age = 0;
        uint32_t recv_time_snapshot = 0;

        portENTER_CRITICAL(&data_mutex);
        current_data = latest_data;
        recv_time_snapshot = last_recv_time;
        data_age = current_time - recv_time_snapshot;
        portEXIT_CRITICAL(&data_mutex);

        if (!system_online_played) {
            dfplayer_play_track(TRACK_SYSTEM_ONLINE);
            system_online_played = true;
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        // Check connection
        if (data_age > 15000 && recv_time_snapshot != 0) { // 15 seconds without data
            if (!connection_lost_played) {
                dfplayer_play_track(TRACK_CONNECTION_LOST);
                connection_lost_played = true;
            }
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        } else if (data_age <= 15000 && recv_time_snapshot != 0) {
            connection_lost_played = false; // Reset when connection recovers
        }

        // Do not process sensor data warnings if we haven't received any data yet
        if (recv_time_snapshot == 0) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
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

        if (recv_time_snapshot != state.last_processed_recv_time) {
            state.last_processed_recv_time = recv_time_snapshot;

            uint16_t track_to_play = update_co2_audio_state(&state, current_data.co2, current_time);
            if (track_to_play == 0) {
                track_to_play = update_temp_audio_state(&state, current_data.temperature, current_time);
            }
            if (track_to_play == 0) {
                track_to_play = update_humidity_audio_state(&state, current_data.humidity, current_time);
            }

            if (track_to_play != 0) {
                dfplayer_play_track(track_to_play);
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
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

static lv_obj_t * main_scr;
static lv_obj_t * temp_chart_scr;
static lv_obj_t * temp_chart;
static lv_chart_series_t * temp_series;

static lv_obj_t * hum_chart_scr;
static lv_obj_t * hum_chart;
static lv_chart_series_t * hum_series;

static lv_obj_t * co2_chart_scr;
static lv_obj_t * co2_chart;
static lv_chart_series_t * co2_series;

// Function to create a beautiful sensor widget
static void create_sensor_widget(lv_obj_t * parent, const char * title, lv_color_t color, int x, int y, lv_obj_t ** arc_out, lv_obj_t ** label_out, int min_val, int max_val, lv_event_cb_t event_cb)
{
    // Container for the widget
    lv_obj_t * panel = lv_obj_create(parent);
    lv_obj_set_size(panel, 140, 160);
    lv_obj_align(panel, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_radius(panel, 15, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x2C3E50), 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    if (event_cb) {
        lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(panel, event_cb, LV_EVENT_CLICKED, NULL);
    }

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
    ESP_LOGI(TAG, "Audio button clicked. Playing track 10.");
    dfplayer_play_track(10);
}

static void back_btn_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_CLICKED) {
        lv_scr_load_anim(main_scr, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 300, 0, false);
    }
}

static void temp_widget_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_CLICKED) {
        lv_scr_load_anim(temp_chart_scr, LV_SCR_LOAD_ANIM_MOVE_LEFT, 300, 0, false);
    }
}

static void hum_widget_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_CLICKED) {
        lv_scr_load_anim(hum_chart_scr, LV_SCR_LOAD_ANIM_MOVE_LEFT, 300, 0, false);
    }
}

static void co2_widget_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_CLICKED) {
        lv_scr_load_anim(co2_chart_scr, LV_SCR_LOAD_ANIM_MOVE_LEFT, 300, 0, false);
    }
}

// Reusable function to create a chart screen
static void create_chart_screen(lv_obj_t ** scr_out,
                                lv_obj_t ** chart_out,
                                lv_chart_series_t ** series_out,
                                const char * title_text,
                                lv_color_t line_color,
                                int y_min,
                                int y_max,
                                int y_major_cnt,
                                int y_axis_label_width,
                                int chart_width)
{
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1A252F), 0);
    
    // Back button
    lv_obj_t * back_btn = lv_btn_create(scr);
    lv_obj_set_size(back_btn, 80, 40);
    lv_obj_align(back_btn, LV_ALIGN_TOP_LEFT, 10, 10);
    lv_obj_add_event_cb(back_btn, back_btn_event_cb, LV_EVENT_CLICKED, NULL);
    
    lv_obj_t * back_label = lv_label_create(back_btn);
    lv_label_set_text(back_label, "Back");
    lv_obj_center(back_label);
    
    // Chart Title
    lv_obj_t * title = lv_label_create(scr);
    lv_label_set_text(title, title_text);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);

    // Chart
    lv_obj_t * chart = lv_chart_create(scr);
    lv_obj_set_size(chart, chart_width, 180);
    lv_obj_align(chart, LV_ALIGN_CENTER, 28, 10);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);   
    
    // Beautiful Chart Styling
    lv_obj_set_style_bg_color(chart, lv_color_hex(0x2C3E50), 0);
    lv_obj_set_style_border_width(chart, 0, 0);
    lv_obj_set_style_radius(chart, 10, 0);
    lv_obj_set_style_line_color(chart, lv_color_hex(0x34495E), LV_PART_MAIN); // Grid lines
    lv_obj_set_style_text_color(chart, lv_color_hex(0xBDC3C7), LV_PART_TICKS); // Tick texts
    
    // Config: 120 points (10 mins @ 5s each)
    lv_chart_set_point_count(chart, 120);
    lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
    
    // Y axis range
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, y_min, y_max);
    
    // Add Y axis ticks
    lv_chart_set_axis_tick(chart, LV_CHART_AXIS_PRIMARY_Y, 10, 5, y_major_cnt, 4, true, y_axis_label_width);
    
    // Add X axis ticks (3 major ticks, no automatic labels)
    lv_chart_set_axis_tick(chart, LV_CHART_AXIS_PRIMARY_X, 10, 5, 3, 5, false, 0);
    
    // Custom X-axis labels underneath
    lv_obj_t * lbl_now = lv_label_create(scr);
    lv_label_set_text(lbl_now, "Now");
    lv_obj_set_style_text_color(lbl_now, lv_color_hex(0xBDC3C7), 0);
    lv_obj_align_to(lbl_now, chart, LV_ALIGN_OUT_BOTTOM_RIGHT, 10, 10);
    
    lv_obj_t * lbl_10m = lv_label_create(scr);
    lv_label_set_text(lbl_10m, "-10 Min");
    lv_obj_set_style_text_color(lbl_10m, lv_color_hex(0xBDC3C7), 0);
    lv_obj_align_to(lbl_10m, chart, LV_ALIGN_OUT_BOTTOM_LEFT, -10, 10);
    
    lv_obj_t * lbl_5m = lv_label_create(scr);
    lv_label_set_text(lbl_5m, "-5 Min");
    lv_obj_set_style_text_color(lbl_5m, lv_color_hex(0xBDC3C7), 0);
    lv_obj_align_to(lbl_5m, chart, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

    // Hide dots to make line smoother
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);
    
    // Make the line thick and prominent
    lv_obj_set_style_line_width(chart, 4, LV_PART_ITEMS);

    // Add series
    *series_out = lv_chart_add_series(chart, line_color, LV_CHART_AXIS_PRIMARY_Y);
    *scr_out = scr;
    *chart_out = chart;
}

static void build_chart_ui(void)
{
    create_chart_screen(&temp_chart_scr, &temp_chart, &temp_series, "Temperature (Last 10 Min)", lv_color_hex(0xE74C3C), 10, 40, 7, 44, 360);
    create_chart_screen(&hum_chart_scr, &hum_chart, &hum_series, "Humidity (Last 10 Min)", lv_color_hex(0x3498DB), 20, 90, 8, 44, 360);
    create_chart_screen(&co2_chart_scr, &co2_chart, &co2_series, "CO2 (Last 10 Min)", lv_color_hex(0x2ECC71), 400, 2000, 5, 64, 340);
}

// Build the main UI
static void build_ui(void)
{
    lvgl_port_lock(0);

    main_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(main_scr, lv_color_hex(0x1A252F), 0); // Dark background

    // Create 3 symmetric widgets for Temp, Hum, CO2
    // Screen is 480x320 landscape. Center is (0,0).
    // Left widget (Temp)
    create_sensor_widget(main_scr, "Temperature", lv_color_hex(0xE74C3C), -150, -10, &temp_arc, &temp_label, -10, 50, temp_widget_event_cb);
    
    // Center widget (Humidity)
    create_sensor_widget(main_scr, "Humidity", lv_color_hex(0x3498DB), 0, -10, &hum_arc, &hum_label, 0, 100, hum_widget_event_cb);
    
    // Right widget (CO2)
    create_sensor_widget(main_scr, "CO2 (ppm)", lv_color_hex(0x2ECC71), 150, -10, &co2_arc, &co2_label, 400, 2000, co2_widget_event_cb);

    // Main Title
    lv_obj_t * main_title = lv_label_create(main_scr);
    lv_label_set_text(main_title, "Environmental Monitoring System");
    lv_obj_set_style_text_font(main_title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(main_title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(main_title, LV_ALIGN_TOP_MID, 0, 20);

    // Audio Test Button
    lv_obj_t * audio_btn = lv_btn_create(main_scr);
    lv_obj_align(audio_btn, LV_ALIGN_BOTTOM_MID, 0, -30);
    lv_obj_add_event_cb(audio_btn, audio_btn_event_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t * audio_label = lv_label_create(audio_btn);
    lv_label_set_text(audio_label, "Play Audio");
    lv_obj_center(audio_label);

    build_chart_ui();
    
    lv_scr_load(main_scr);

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
            if (temp_chart && temp_series) {
                lv_chart_set_next_value(temp_chart, temp_series, (int)data.temperature);
            }
            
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
            if (hum_chart && hum_series) {
                lv_chart_set_next_value(hum_chart, hum_series, (int)data.humidity);
            }
            snprintf(buf, sizeof(buf), "%.1f%%", data.humidity);
            lv_obj_set_style_text_font(hum_label, &lv_font_montserrat_20, 0);
            lv_label_set_text(hum_label, buf);
            
            // Update CO2
            lv_arc_set_value(co2_arc, data.co2);
            if (co2_chart && co2_series) {
                lv_chart_set_next_value(co2_chart, co2_series, (int)data.co2);
            }
            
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
