// microWakeWord engine. Tuned to the actual trained "のんちゃん" model
// (stream_state_internal_quant.tflite): input int8 [1,3,40], output uint8 [1,1],
// 13 ops, 6 streaming-state resource variables. Not in CMakeLists yet - it needs
// the esp-tflite-micro component and the model embedded. Once both are in, this
// compiles and bluetti_mic feeds it like bluetti_wake.
//
//   idf_component.yml:   espressif/esp-tflite-micro: "^1.4"
//   main/CMakeLists.txt: add "bluetti_mww.cpp" to SRCS, and
//                        EMBED_FILES "nonchan.tflite"   (the trained model)
#include "bluetti_mww.h"
#include "mww_logic.h"

#include <math.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend_util.h"

static const char *TAG = "mww";

// The model, embedded in the app (61 KB). EMBED_FILES "nonchan.tflite" makes these.
extern const uint8_t nonchan_tflite_start[] asm("_binary_nonchan_tflite_start");
extern const uint8_t nonchan_tflite_end[]   asm("_binary_nonchan_tflite_end");

// frontend: micro_speech preprocessor, 40 features / 30 ms window / 10 ms step, 16 kHz.
static const int SR = 16000, N_FEAT = 40, WIN_MS = 30, STEP_MS = 10;
static const int STEP_SAMP = SR * STEP_MS / 1000;   // 160 samples = one feature frame
static const int STRIDE = 3;                        // model input is [1,3,40]: 3 frames per invoke
static const int N_VARS = 6;                        // streaming-state resource variables in the model
static const int ARENA = 48 * 1024;                 // trim to interp.arena_used_bytes() later

static struct FrontendConfig s_fcfg;
static struct FrontendState s_fstate;
static bool s_fopen = false;

static uint8_t *s_arena = nullptr;
static const tflite::Model *s_model = nullptr;
static tflite::MicroInterpreter *s_interp = nullptr;
static TfLiteTensor *s_in = nullptr, *s_out = nullptr;
static mww_state_t s_state = MWW_NONE;
static char s_err[64] = "";

static MwwGate s_gate;
static int s_cutPct = 90;
static int16_t s_fbuf[STRIDE][N_FEAT];   // fresh frames collected toward the next invoke
static int s_fn = 0;

mww_state_t bluetti_mww_state(void) { return s_state; }
int bluetti_mww_progress(void) { return 100; }
const char *bluetti_mww_error(void) { return s_err; }
const char *bluetti_mww_words(void) { return "のんちゃん"; }
int bluetti_mww_score(void) { return s_gate.score() / 10; }
int bluetti_mww_cut(void) { return s_cutPct; }
void bluetti_mww_set_cut(int v) {
  if (v < 1) v = 1; else if (v > 99) v = 99;
  s_cutPct = v;
  s_gate.cut = v * 10;
}
void bluetti_mww_clean(void) {
  s_gate.clean();
  s_fn = 0;
  if (s_interp) s_interp->Reset();   // clear the streaming state so a new listen starts fresh
}

void bluetti_mww_begin(void) {
  s_gate.cut = s_cutPct * 10;
  s_state = (nonchan_tflite_end > nonchan_tflite_start) ? MWW_READY : MWW_FAILED;
}
void bluetti_mww_fetch(void) {}   // model is embedded; nothing to download
void bluetti_mww_tick(void) {}

bool bluetti_mww_load(void) {
  if (s_interp) return true;
  s_model = tflite::GetModel(nonchan_tflite_start);
  if (s_model->version() != TFLITE_SCHEMA_VERSION) { strcpy(s_err, "model schema"); return false; }
  if (!s_arena) s_arena = (uint8_t *)heap_caps_aligned_alloc(16, ARENA, MALLOC_CAP_SPIRAM);
  if (!s_arena) { strcpy(s_err, "no memory"); return false; }

  // Exactly the ops the trained model uses (from the tflite analysis).
  static tflite::MicroMutableOpResolver<13> res;
  res.AddConcatenation();
  res.AddConv2D();
  res.AddDepthwiseConv2D();
  res.AddFullyConnected();
  res.AddLogistic();
  res.AddReshape();
  res.AddStridedSlice();
  res.AddSplitV();
  res.AddQuantize();
  res.AddCallOnce();
  res.AddVarHandle();
  res.AddReadVariable();
  res.AddAssignVariable();

  // Stateful streaming model: it keeps 6 resource variables across invokes.
  tflite::MicroAllocator *alloc = tflite::MicroAllocator::Create(s_arena, ARENA);
  tflite::MicroResourceVariables *vars = tflite::MicroResourceVariables::Create(alloc, N_VARS);
  static tflite::MicroInterpreter interp(s_model, res, alloc, vars);
  if (interp.AllocateTensors() != kTfLiteOk) { strcpy(s_err, "allocate"); return false; }
  s_interp = &interp;
  s_in = interp.input(0);
  s_out = interp.output(0);
  ESP_LOGI(TAG, "ready: arena %u B, in %d B, out %d B", (unsigned)interp.arena_used_bytes(),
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
int bluetti_mww_chunk(void) { return STEP_SAMP; }

// Fed STEP_SAMP (160) samples at 16 kHz. One frontend frame per call; every STRIDE
// fresh (non-overlapping) frames is one model invoke -> one probability.
bool bluetti_mww_feed(int16_t *pcm) {
  if (!s_fopen || !s_interp) return false;
  size_t used = 0;
  struct FrontendOutput out = FrontendProcessSamples(&s_fstate, pcm, STEP_SAMP, &used);
  if (out.size != (size_t)N_FEAT) return false;   // no full frame produced

  for (int c = 0; c < N_FEAT; c++) s_fbuf[s_fn][c] = (int16_t)out.values[c];
  if (++s_fn < STRIDE) return false;
  s_fn = 0;   // consumed these 3; the next 3 are fresh (state carries the history)

  // quantize the 3x40 frames into the int8 input via its own scale/zero.
  const float scale = s_in->params.scale ? s_in->params.scale : 1.0f;
  const int zp = s_in->params.zero_point;
  int8_t *q = s_in->data.int8;
  int k = 0;
  for (int f = 0; f < STRIDE; f++)
    for (int c = 0; c < N_FEAT; c++, k++) {
      int v = (int)lroundf(s_fbuf[f][c] / scale) + zp;
      q[k] = (int8_t)(v < -128 ? -128 : v > 127 ? 127 : v);
    }

  if (s_interp->Invoke() != kTfLiteOk) return false;

  // output: uint8 [1,1], probability = (v - zero) * scale  (scale = 1/256).
  float p;
  if (s_out->type == kTfLiteUInt8)
    p = (s_out->data.uint8[0] - s_out->params.zero_point) * s_out->params.scale;
  else if (s_out->type == kTfLiteInt8)
    p = (s_out->data.int8[0] - s_out->params.zero_point) * s_out->params.scale;
  else
    p = s_out->data.f[0];

  int permille = (int)(p * 1000.0f + 0.5f);
  const int64_t ms = esp_timer_get_time() / 1000;
  return s_gate.step(permille, ms);
}
