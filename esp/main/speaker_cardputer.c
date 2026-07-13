// speaker_cardputer.c - Cardputer NS4168 I2S speaker driver (event beeps)
//
// The Cardputer has an NS4168 mono class-D amp on I2S: BCLK=G41, SDATA=G42,
// LRCLK=G43. A low-priority task plays short two-tone jingles queued by
// speaker_cardputer_play() — connect/disconnect/USB feedback sounds.
// Sine tones with a short fade-out to avoid clicks.

#include "speaker_cardputer.h"

#ifdef BOARD_CARDPUTER

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/i2s_std.h"
#include <math.h>
#include <stdio.h>

#define SPK_PIN_BCLK  41
#define SPK_PIN_DOUT  42
#define SPK_PIN_LRCK  43

#define SPK_SAMPLE_RATE 16000
#define SPK_AMPLITUDE   7000   // of 32767 — comfortable volume

static i2s_chan_handle_t tx_chan = NULL;
static QueueHandle_t beep_queue = NULL;

typedef struct { uint16_t freq; uint16_t ms; } note_t;

// Two-tone jingles per event (freq 0 = pause)
static const note_t jingle_connect[]    = { { 784, 70 }, { 1175, 110 } };
static const note_t jingle_disconnect[] = { { 659, 70 }, { 440, 130 } };
static const note_t jingle_usb[]        = { { 1047, 60 }, { 0, 30 }, { 1568, 90 } };

static void play_note(uint16_t freq, uint16_t ms)
{
    int total = (SPK_SAMPLE_RATE * ms) / 1000;
    if (total <= 0) return;

    static int16_t buf[256];
    float phase = 0.0f;
    float step = (freq > 0) ? (2.0f * (float)M_PI * freq / SPK_SAMPLE_RATE) : 0.0f;
    int fade = total / 5;  // last 20%: linear fade-out (no click)

    int done = 0;
    while (done < total) {
        int n = total - done;
        if (n > 256) n = 256;
        for (int i = 0; i < n; i++) {
            int idx = done + i;
            float amp = SPK_AMPLITUDE;
            if (idx > total - fade) {
                amp = amp * (total - idx) / (float)fade;
            }
            buf[i] = (freq > 0) ? (int16_t)(sinf(phase) * amp) : 0;
            phase += step;
        }
        size_t written = 0;
        i2s_channel_write(tx_chan, buf, n * sizeof(int16_t), &written, portMAX_DELAY);
        done += n;
    }
}

static void speaker_task_fn(void* arg)
{
    (void)arg;
    speaker_event_t ev;
    while (1) {
        if (xQueueReceive(beep_queue, &ev, portMAX_DELAY) != pdTRUE) continue;

        const note_t* notes;
        int count;
        switch (ev) {
            case SPEAKER_EVENT_BT_CONNECT:
                notes = jingle_connect; count = 2; break;
            case SPEAKER_EVENT_BT_DISCONNECT:
                notes = jingle_disconnect; count = 2; break;
            case SPEAKER_EVENT_USB_CONNECT:
            default:
                notes = jingle_usb; count = 3; break;
        }

        i2s_channel_enable(tx_chan);
        for (int i = 0; i < count; i++) {
            play_note(notes[i].freq, notes[i].ms);
        }
        // Small silence tail so the amp doesn't cut the last samples
        play_note(0, 20);
        i2s_channel_disable(tx_chan);
    }
}

void speaker_cardputer_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    if (i2s_new_channel(&chan_cfg, &tx_chan, NULL) != ESP_OK) {
        printf("[speaker] I2S channel init failed\n");
        return;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SPK_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = SPK_PIN_BCLK,
            .ws   = SPK_PIN_LRCK,
            .dout = SPK_PIN_DOUT,
            .din  = I2S_GPIO_UNUSED,
        },
    };
    if (i2s_channel_init_std_mode(tx_chan, &std_cfg) != ESP_OK) {
        printf("[speaker] I2S std mode init failed\n");
        tx_chan = NULL;
        return;
    }

    beep_queue = xQueueCreate(4, sizeof(speaker_event_t));
    xTaskCreate(speaker_task_fn, "speaker", 3072, NULL, 1, NULL);
    printf("[speaker] NS4168 ready (I2S BCLK=%d DOUT=%d LRCK=%d)\n",
           SPK_PIN_BCLK, SPK_PIN_DOUT, SPK_PIN_LRCK);
}

void speaker_cardputer_play(speaker_event_t event)
{
    if (!beep_queue) return;
    xQueueSend(beep_queue, &event, 0);  // drop if queue full
}

#else // !BOARD_CARDPUTER

void speaker_cardputer_init(void) {}
void speaker_cardputer_play(speaker_event_t event) { (void)event; }

#endif // BOARD_CARDPUTER
