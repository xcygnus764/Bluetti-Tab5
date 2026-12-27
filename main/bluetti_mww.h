// microWakeWord on the Tab5's own CPU (TFLite Micro + the micro_speech frontend).
// A drop-in alternative to bluetti_wake (WakeNet): same call shape, so the mic task
// feeds it the same 16 kHz PCM. The word is a small int8 .tflite model the user
// trains themselves (Piper TTS, any language incl. Japanese), kept in the flash
// behind ota_1 like the WakeNet model and fetched once from ota/mww/.
//
// Pipeline per call: PCM -> micro frontend (40 log-mel features / 10 ms) ->
// streaming model (~every 30 ms -> a probability) -> MwwGate (mww_logic.h) -> hit.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { MWW_NONE, MWW_FETCH, MWW_STORE, MWW_READY, MWW_FAILED } mww_state_t;

void bluetti_mww_begin(void);          // look what model is in the flash
mww_state_t bluetti_mww_state(void);
int  bluetti_mww_progress(void);       // 0-100 while fetching / storing
const char *bluetti_mww_error(void);
const char *bluetti_mww_words(void);   // the trained word, e.g. "のんちゃん"
void bluetti_mww_fetch(void);          // download the model from ota/mww/ into the flash
void bluetti_mww_tick(void);           // UI loop: store the fetched model piece by piece
bool bluetti_mww_load(void);           // UI loop: model flash -> PSRAM, build the interpreter

// microphone task only:
bool bluetti_mww_open(void);           // ready the frontend + tensors
void bluetti_mww_close(void);
int  bluetti_mww_chunk(void);          // samples at 16 kHz to feed per call (one frontend step)
bool bluetti_mww_feed(int16_t *pcm);   // true: the word was just heard
void bluetti_mww_clean(void);          // forget recent audio (after a hit / on stop)

int  bluetti_mww_score(void);          // 0-100: how sure the last window was
int  bluetti_mww_cut(void);            // fire cutoff, 0-100 (set by the owner)
void bluetti_mww_set_cut(int v);
