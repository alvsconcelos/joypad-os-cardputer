// speaker_cardputer.h - Cardputer NS4168 I2S speaker (event beeps)

#ifndef SPEAKER_CARDPUTER_H
#define SPEAKER_CARDPUTER_H

typedef enum {
    SPEAKER_EVENT_BT_CONNECT,     // rising two-tone
    SPEAKER_EVENT_BT_DISCONNECT,  // falling two-tone
    SPEAKER_EVENT_USB_CONNECT,    // short confirmation chirp
} speaker_event_t;

// Initialize the I2S channel and playback task.
void speaker_cardputer_init(void);

// Queue an event jingle (non-blocking; safe from the main loop).
void speaker_cardputer_play(speaker_event_t event);

#endif // SPEAKER_CARDPUTER_H
