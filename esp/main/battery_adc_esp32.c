// battery_adc_esp32.c - Battery level monitoring via ADC (Cardputer)
//
// The Cardputer has no fuel gauge chip; battery voltage is read through a
// 2:1 divider on GPIO10 (ADC1 channel 9), same as M5Unified's Power_Class.
// A low-priority FreeRTOS task samples the voltage periodically, converts it
// to a LiPo percentage and publishes it via router_set_onboard_battery() so
// the status display and the SInput report both carry the charge level.
// There is no charging-detect pin, so charging is always reported false.

#include "core/router/router.h"

#ifdef BOARD_CARDPUTER

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include <stdio.h>

#define BATTERY_ADC_UNIT      ADC_UNIT_1
#define BATTERY_ADC_CHANNEL   ADC_CHANNEL_9   // GPIO10
#define BATTERY_ADC_ATTEN     ADC_ATTEN_DB_12
#define BATTERY_DIVIDER_RATIO 2               // 2:1 divider (M5Unified _adc_ratio=2.0)

#define BATTERY_TASK_STACK_SIZE    2560
#define BATTERY_TASK_PRIORITY      1
#define BATTERY_UPDATE_INTERVAL_MS 30000
#define BATTERY_SAMPLES            8

static adc_oneshot_unit_handle_t adc_handle = NULL;
static adc_cali_handle_t cali_handle = NULL;

// LiPo voltage (mV) -> percent, simple discharge curve
static int voltage_to_percent(int mv)
{
    static const struct { int mv; int pct; } curve[] = {
        { 4150, 100 }, { 4050, 90 }, { 3970, 80 }, { 3900, 70 },
        { 3840, 60 },  { 3790, 50 }, { 3750, 40 }, { 3700, 30 },
        { 3650, 20 },  { 3550, 10 }, { 3400, 5 },  { 3300, 0 },
    };
    if (mv >= curve[0].mv) return 100;
    for (unsigned i = 1; i < sizeof(curve) / sizeof(curve[0]); i++) {
        if (mv >= curve[i].mv) {
            // Linear interpolation between curve points
            int dv = curve[i - 1].mv - curve[i].mv;
            int dp = curve[i - 1].pct - curve[i].pct;
            return curve[i].pct + (mv - curve[i].mv) * dp / dv;
        }
    }
    return 0;
}

static int read_battery_mv(void)
{
    int sum = 0, n = 0;
    for (int i = 0; i < BATTERY_SAMPLES; i++) {
        int raw;
        if (adc_oneshot_read(adc_handle, BATTERY_ADC_CHANNEL, &raw) != ESP_OK) continue;
        int mv = 0;
        if (cali_handle && adc_cali_raw_to_voltage(cali_handle, raw, &mv) == ESP_OK) {
            sum += mv;
        } else {
            // Uncalibrated fallback: 12-bit full scale ~= 3100mV @ 12dB atten
            sum += raw * 3100 / 4095;
        }
        n++;
    }
    if (n == 0) return -1;
    return (sum / n) * BATTERY_DIVIDER_RATIO;
}

static void battery_task_fn(void *arg)
{
    (void)arg;
    while (1) {
        int mv = read_battery_mv();
        if (mv > 0) {
            int pct = voltage_to_percent(mv);
            router_set_onboard_battery(pct, false);
        }
        vTaskDelay(pdMS_TO_TICKS(BATTERY_UPDATE_INTERVAL_MS));
    }
}

void battery_adc_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = BATTERY_ADC_UNIT,
    };
    if (adc_oneshot_new_unit(&unit_cfg, &adc_handle) != ESP_OK) {
        printf("[battery] ADC unit init failed\n");
        return;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = BATTERY_ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    adc_oneshot_config_channel(adc_handle, BATTERY_ADC_CHANNEL, &chan_cfg);

    // Calibration (curve fitting is the ESP32-S3 scheme)
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = BATTERY_ADC_UNIT,
        .chan = BATTERY_ADC_CHANNEL,
        .atten = BATTERY_ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali_handle) != ESP_OK) {
        cali_handle = NULL;  // fall back to raw conversion
    }

    // Publish an initial reading immediately, then update from the task
    int mv = read_battery_mv();
    if (mv > 0) {
        int pct = voltage_to_percent(mv);
        router_set_onboard_battery(pct, false);
        printf("[battery] ADC monitor started (%dmV, %d%%)\n", mv, pct);
    } else {
        printf("[battery] ADC monitor started (no reading yet)\n");
    }

    xTaskCreate(battery_task_fn, "battery", BATTERY_TASK_STACK_SIZE,
                NULL, BATTERY_TASK_PRIORITY, NULL);
}

#else // !BOARD_CARDPUTER

void battery_adc_init(void) {}

#endif // BOARD_CARDPUTER
