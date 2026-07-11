// keyboard_cardputer.h - M5Stack Cardputer 56-key matrix keyboard driver

#ifndef KEYBOARD_CARDPUTER_H
#define KEYBOARD_CARDPUTER_H

#include <stdint.h>
#include <stdbool.h>

// Special (non-printable) key codes reported to the callback.
// Printable keys are reported as their unshifted ASCII value.
#define KB_KEY_ESC       0x1B
#define KB_KEY_TAB       0x09
#define KB_KEY_BACKSPACE 0x08
#define KB_KEY_ENTER     0x0D
#define KB_KEY_FN        0x80
#define KB_KEY_SHIFT     0x81
#define KB_KEY_CTRL      0x82
#define KB_KEY_OPT       0x83
#define KB_KEY_ALT       0x84

// Key event callback: fired on press (pressed=true) and release (pressed=false).
typedef void (*keyboard_key_callback_t)(uint8_t key, bool pressed);

// Configure the matrix GPIOs (select 8/9/11, columns 13/15/3/4/5/6/7).
void keyboard_cardputer_init(void);

// Scan the matrix (call from the main loop; internally throttled + debounced).
void keyboard_cardputer_task(void);

// Register the key event callback.
void keyboard_cardputer_set_callback(keyboard_key_callback_t cb);

// True while the given key is held down (debounced state).
bool keyboard_cardputer_key_down(uint8_t key);

#endif // KEYBOARD_CARDPUTER_H
