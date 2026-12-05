/*
 * soh_model.cc
 *
 * Runs the INT8 SoH model with TensorFlow Lite Micro (the esp-tflite-micro
 * component, pulled in by idf_component.yml).
 *
 * The three model headers are read straight from ml/models/c_headers/ in
 * this repo (main/CMakeLists.txt adds that folder to the include path), so
 * a retrained model is picked up by the next build with nothing to copy.
 *
 * The steps match quantize_model.py exactly:
 *   raw features -> (x - mean) / std -> int8 -> model -> dequantize -> x100
 */
#include <cmath>
#include "soh_model.h"

#include "model_data.h"
#include "scaling_params.h"
#include "quantization_params.h"

/* micro_interpreter.h brings in the flatbuffer schema (GetModel and
 * TFLITE_SCHEMA_VERSION). The schema header itself moved between
 * esp-tflite-micro releases, so it isn't included by path here. */
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "esp_log.h"

static_assert(NUM_FEATURES == 2,
              "This firmware expects the 2-feature model {v_drop_window, temp_rise}. "
              "If you went back to 3 features, update soh_model_predict().");

namespace {
const char *TAG = "soh_model";

/* 8 KB is plenty for a 2-16-8-1 model. soh_model_init() logs how much it
 * really used, so this can be trimmed later. */
constexpr int kArenaSize = 8 * 1024;
alignas(16) uint8_t g_arena[kArenaSize];

tflite::MicroInterpreter *g_interpreter = nullptr;
}  // namespace

extern "C" bool soh_model_init(void)
{
    const tflite::Model *model = tflite::GetModel(g_soh_model_data);
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        ESP_LOGE(TAG, "model schema %lu, runtime wants %d",
                 (unsigned long)model->version(), TFLITE_SCHEMA_VERSION);
        return false;
    }

    /* Dense layers with ReLU come out as FULLY_CONNECTED with the ReLU fused
     * in. The other three are registered in case a later conversion splits
     * the ReLU out or keeps float input/output. Unused ops cost almost nothing. */
    static tflite::MicroMutableOpResolver<4> resolver;
    resolver.AddFullyConnected();
    resolver.AddRelu();
    resolver.AddQuantize();
    resolver.AddDequantize();

    static tflite::MicroInterpreter interpreter(model, resolver, g_arena, kArenaSize);
    if (interpreter.AllocateTensors() != kTfLiteOk) {
        ESP_LOGE(TAG, "AllocateTensors failed, try a bigger arena");
        return false;
    }
    g_interpreter = &interpreter;
    ESP_LOGI(TAG, "model ready, arena used %u of %d bytes",
             (unsigned)interpreter.arena_used_bytes(), kArenaSize);
    return true;
}

extern "C" float soh_model_predict(float v_drop_window, float temp_rise)
{
    if (g_interpreter == nullptr || std::isnan(v_drop_window) || std::isnan(temp_rise)) {
        return NAN;
    }

    /* Same order as FEATURE_NAMES in the ML repo's config.py */
    const float raw[NUM_FEATURES] = { v_drop_window, temp_rise };
    float norm[NUM_FEATURES];
    normalize_features(raw, norm);

    TfLiteTensor *input = g_interpreter->input(0);
    if (input->type != kTfLiteInt8) {
        return NAN;   /* this wrapper expects a fully INT8 model */
    }
    for (int i = 0; i < NUM_FEATURES; i++) {
        input->data.int8[i] = quantize_input(norm[i]);
    }

    if (g_interpreter->Invoke() != kTfLiteOk) {
        return NAN;
    }

    TfLiteTensor *output = g_interpreter->output(0);
    if (output->type != kTfLiteInt8) {
        return NAN;
    }
    float soh = dequantize_output(output->data.int8[0]);

    /* The dashboard contract only accepts 0 to 100 %. */
    if (soh < 0.0f) soh = 0.0f;
    if (soh > 100.0f) soh = 100.0f;
    return soh;
}