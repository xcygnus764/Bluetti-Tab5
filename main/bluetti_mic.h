// Spoken commands over the Tab5's own microphones: one sentence after the MIC button is
// recorded, put into words by a speech service on the net (the owner's own key) and
// handed to the screen (say_logic.h understands it). Nothing is recorded otherwise; the
// sound is kept nowhere, neither sound nor words go into a log.
// With "call by name" on, the wake word (bluetti_wake.h) is listened for on the Tab5 itself
// and does what the button does; only the sentence after it goes out.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { MIC_IDLE, MIC_LISTEN, MIC_SEND, MIC_TEXT, MIC_ERROR } mic_state_t;
void bluetti_mic_begin(void);            // reads the key (NVS)
void bluetti_mic_tick(void);             // UI loop
int bluetti_mic_call(void);              // called by name: 0 off, 1 on, 2 on and eager
void bluetti_mic_set_call(int v);
void bluetti_mic_selftest(void);
void bluetti_mic_rest(void);              // give the memory back for 20 s, returns when it is done
bool bluetti_mic_hears(void);            // it listens for its name now
bool bluetti_mic_called(void);           // once after a call: a sentence is being listened to
bool bluetti_mic_by_name(void);          // the one now began with a call
bool bluetti_mic_ready(void);            // a key is there
bool bluetti_mic_start(void);
void bluetti_mic_stop(void);             // enough said: send it
void bluetti_mic_cancel(void);
mic_state_t bluetti_mic_state(void);
int bluetti_mic_loud(int64_t *atUs);      // the last loud sound (a car door, the start) while it listens for its name: level, when
int bluetti_mic_level(void);             // 0-100 while listening
const char *bluetti_mic_text(void);      // MIC_TEXT: the words
const char *bluetti_mic_error(void);     // MIC_ERROR
void bluetti_mic_done(void);             // seen: back to idle
int bluetti_mic_ms(void);                // the service took this long
bool bluetti_mic_set_key(const char *k);  // "" = forget; false: not a key
void bluetti_mic_key_hint(char *out, int n);  // "Groq ...ab12"
