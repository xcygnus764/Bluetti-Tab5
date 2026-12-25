// The wake word: WakeNet10 of ESP-SR listens on the Tab5 itself, nothing leaves it.
// Its model (0.4 MB) is not in the program: fetched once from ota/wake/ on GitHub and
// kept in the flash behind the two program slots, so another word needs no new program.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { WAKE_NONE, WAKE_FETCH, WAKE_STORE, WAKE_READY, WAKE_FAILED } wake_state_t;
void bluetti_wake_begin(void);             // looks what is in the flash
wake_state_t bluetti_wake_state(void);
int bluetti_wake_progress(void);           // 0-100 while fetching / storing
const char *bluetti_wake_error(void);
const char *bluetti_wake_words(void);      // "アイリス"
void bluetti_wake_fetch(void);
void bluetti_wake_tick(void);              // UI loop: stores the fetched model piece by piece
bool bluetti_wake_load(void);              // UI loop
// for the microphone task only:
bool bluetti_wake_open(void);
void bluetti_wake_close(void);
int bluetti_wake_chunk(void);              // samples at 16 kHz per call
bool bluetti_wake_feed(int16_t *pcm);      // true: called
void bluetti_wake_clean(void);             // forget what was heard
void bluetti_wake_selftest(void);          // a machine voice says the word, straight into the engine: results in EVENTS
// how well the sound fits the word, percent: the best of the last seconds, and what is needed
int bluetti_wake_score(void);
int bluetti_wake_limit(void);              // set by the owner, 20-70
void bluetti_wake_set_limit(int v);
void bluetti_wake_test_begin(void);        // "..." until the test is through
const char *bluetti_wake_test_text(void);  // "" = not run
