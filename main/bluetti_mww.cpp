// microWakeWord engine - SCAFFOLD. Not in CMakeLists yet: it needs the
// esp-tflite-micro component and a trained model, and the op set / input scaling
// must be confirmed against that model. The detection decision (mww_logic.h) and
// this wiring are the foundation; see the three [INTEGRATION] notes below.
//
//   idf_component.yml:  espressif/esp-tflite-micro: "^1.4"
//   (the micro_speech frontend ships inside that component's tflite-micro tree)
#include "bluetti_mww.h"
#include "mww_logic.h"

#include <math.h>
#include <string.h>
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"

#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend_util.h"

static const char *TAG = "mww";

// --- frontend: micro_speech preprocessor, 40 features / 30 ms window, 10 ms step,
//     16 kHz mono. These match what microWakeWord trains against. ---
static const int SR = 16000, N_FEAT = 40, WIN_MS = 30, STEP_MS = 10;
static const int STEP_SAMP = SR * STEP_MS / 1000;   // 160 samples = one frontend frame
static const int STRIDE = 3;                        // infer every 30 ms = every 3 frames
static struct FrontendConfig s_fcfg;
static struct FrontendState s_fstate;
static bool s_fopen = false;

// --- interpreter / arena (PSRAM). Generous; trim to arena_used_bytes() once the
//     real model is in hand. ---
static const int ARENA = 48 * 1024;
static uint8_t *s_arena = nullptr;
static const tflite::Model *s_model = nullptr;
static tflite::MicroInterpreter *s_interp = nullptr;
static TfLiteTensor *s_in = nullptr, *s_out = nullptr;

// --- model bytes in PSRAM (loaded from flash) ---
// [INTEGRATION 1] microWakeWord replaces WakeNet, so the model reuses the same 1 MB
// flash slot behind ota_1 (bluetti_wake's AT/ROOM) with its own magic "MWW1".
// begin()/fetch()/tick() mirror bluetti_wake.cpp's store exactly; omitted here to
// keep the scaffold about the inference path. For now load a blob set elsewhere.
static uint8_t *s_blob = nullptr;
static size_t s_blobLen = 0;
static mww_state_t s_state = MWW_NONE;
static char s_err[64] = "";
static char s_words[32] = "";

// --- decision ---
static MwwGate s_gate;
static int s_cutPct = 90;                 // UI 0-100; MwwGate.cut is permille
static int16_t s_frames[STRIDE][N_FEAT];  // the newest STRIDE frames (frontend output)
static int s_nframes = 0;

mww_state_t bluetti_mww_state(void) { return s_state; }
int bluetti_mww_progress(void) { return 0; }
const char *bluetti_mww_error(void) { return s_err; }
const char *bluetti_mww_words(void) { return s_words; }
int bluetti_mww_score(void) { return s_gate.score() / 10; }   // permille -> percent
int bluetti_mww_cut(void) { return s_cutPct; }
void bluetti_mww_set_cut(int v) {
  if (v < 1) v = 1; else if (v > 99) v = 99;
  s_cutPct = v;
  s_gate.cut = v * 10;
}
void bluetti_mww_clean(void) { s_gate.clean(); s_nframes = 0; }

void bluetti_mww_begin(void) {
  s_gate.cut = s_cutPct * 10;
  // [INTEGRATION 1] read the "MWW1" header from the flash slot; set s_state/s_words.
  // (same esp_flash_read + CRC check as bluetti_wake_begin)
}
void bluetti_mww_fetch(void) { /* [INTEGRATION 1] download ota/mww/ -> flash, mirror bluetti_wake_fetch */ }
void bluetti_mww_tick(void) { /* [INTEGRATION 1] store piece by piece, mirror bluetti_wake_tick */ }

bool bluetti_mww_load(void) {
  if (s_interp) return true;
  if (!s_blob || s_blobLen == 0) { strcpy(s_err, "no model"); return false; }
  s_model = tflite::GetModel(s_blob);
  if (s_model->version() != TFLITE_SCHEMA_VERSION) { strcpy(s_err, "model schema"); return false; }
  if (!s_arena) s_arena = (uint8_t *)heap_caps_aligned_alloc(16, ARENA, MALLOC_CAP_SPIRAM);
  if (!s_arena) { strcpy(s_err, "no memory"); return false; }

  // [INTEGRATION 2] Op set: confirm against the trained model. microWakeWord's
  // mixednet/inception streaming models use these; add/remove to match exactly
  // (a missing op fails AllocateTensors with "Didn't find op for builtin opcode").
  static tflite::MicroMutableOpResolver<10> res;
  res.AddConv2D();
  res.AddDepthwiseConv2D();
  res.AddFullyConnected();
  res.AddAveragePool2D();
  res.AddMaxPool2D();
  res.AddReshape();
  res.AddAdd();
  res.AddMul();
  res.AddLogistic();
  res.AddQuantize();

  static tflite::MicroInterpreter interp(s_model, res, s_arena, ARENA);
  if (interp.AllocateTensors() != kTfLiteOk) { strcpy(s_err, "allocate"); return false; }
  s_interp = &interp;
  s_in = interp.input(0);
  s_out = interp.output(0);
  ESP_LOGI(TAG, "ready: arena %u B, in %d out %d", (unsigned)interp.arena_used_bytes(),
           (int)s_in->bytes, (int)s_out->bytes);
  return true;
}

bool bluetti_mww_open(void) {
  if (s_fopen) return true;
  if (!s_interp && !bluetti_mww_load()) return false;
  FrontendFillConfigWithDefaults(&s_fcfg);
  s_fcfg.window.size_ms = WIN_MS;
  s_fcfg.window.step_size_ms = STEP_MS;
  s_fcfg.filterbank.num_channels = N_FEAT;
  if (!FrontendPopulateState(&s_fcfg, &s_fstate, SR)) { strcpy(s_err, "frontend"); return false; }
  s_fopen = true;
  bluetti_mww_clean();
  return true;
}
void bluetti_mww_close(void) {
  if (s_fopen) { FrontendFreeStateContents(&s_fstate); s_fopen = false; }
}
int bluetti_mww_chunk(void) { return STEP_SAMP; }   // feed one 10 ms frame per call

// Fed STEP_SAMP samples at 16 kHz. Runs the frontend to get one feature frame,
// keeps the newest STRIDE frames, and every STRIDE frames runs one inference.
bool bluetti_mww_feed(int16_t *pcm) {
  if (!s_fopen || !s_interp) return false;
  size_t used = 0;
  struct FrontendOutput out = FrontendProcessSamples(&s_fstate, pcm, STEP_SAMP, &used);
  if (out.size != (size_t)N_FEAT) return false;   // not a full frame yet

  // shift the ring of frames, newest last
  if (s_nframes < STRIDE) s_nframes++;
  for (int i = 1; i < STRIDE; i++) memcpy(s_frames[i - 1], s_frames[i], sizeof(s_frames[0]));
  for (int c = 0; c < N_FEAT; c++) s_frames[STRIDE - 1][c] = (int16_t)out.values[c];
  if (s_nframes < STRIDE) return false;           // warming up

  // [INTEGRATION 3] Input scaling. microWakeWord quantizes the frontend output a
  // specific way; here we requantize through the input tensor's own scale/zero so
  // it is correct for whatever the model expects. Confirm the frame ordering and
  // scaling against the training notebook's preprocessing if recall is off.
  const float scale = s_in->params.scale ? s_in->params.scale : 1.0f;
  const int zp = s_in->params.zero_point;
  int8_t *q = s_in->data.int8;
  const int n = (int)s_in->bytes;
  int k = 0;
  for (int f = 0; f < STRIDE && k < n; f++)
    for (int c = 0; c < N_FEAT && k < n; c++, k++) {
      int v = (int)lroundf(s_frames[f][c] / scale) + zp;
      q[k] = (int8_t)(v < -128 ? -128 : v > 127 ? 127 : v);
    }

  if (s_interp->Invoke() != kTfLiteOk) return false;

  // output: a probability. int8 -> 0..1 via its own quant, then to permille.
  float p;
  if (s_out->type == kTfLiteInt8)
    p = (s_out->data.int8[0] - s_out->params.zero_point) * s_out->params.scale;
  else
    p = s_out->data.f[0];
  int permille = (int)(p * 1000.0f + 0.5f);
  const int64_t ms = esp_timer_get_time() / 1000;
  return s_gate.step(permille, ms);
}
