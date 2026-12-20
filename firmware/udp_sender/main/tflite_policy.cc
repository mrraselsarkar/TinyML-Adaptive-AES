#include "tflite_policy.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

#include "model_data.h"
#include "rl_mask.h"

/*
 * These are the exact symbols from your model_data.h.
 */
extern unsigned char _content_aes_cmdp_lagrangian_ppo_tflite_aes_actor_int8_tflite[];
extern unsigned int _content_aes_cmdp_lagrangian_ppo_tflite_aes_actor_int8_tflite_len;

namespace {

constexpr int kTensorArenaSize = 20 * 1024;
alignas(16) static uint8_t tensor_arena[kTensorArenaSize];

const tflite::Model *model = nullptr;
tflite::MicroInterpreter *interpreter = nullptr;
TfLiteTensor *input = nullptr;
TfLiteTensor *output = nullptr;

static tflite::MicroMutableOpResolver<10> resolver;
static bool is_initialised = false;

static float quant_to_float(int8_t q, float scale, int zero_point)
{
    return ((int)q - zero_point) * scale;
}

static int8_t float_to_quant(float x, float scale, int zero_point)
{
    int32_t q = (int32_t)roundf((x / scale) + (float)zero_point);

    if (q > 127) {
        q = 127;
    }

    if (q < -128) {
        q = -128;
    }

    return (int8_t)q;
}

static void print_tensor_dims(const char *name, TfLiteTensor *tensor)
{
    printf("%s type=%d dims=", name, tensor->type);

    for (int i = 0; i < tensor->dims->size; i++) {
        printf("%d", tensor->dims->data[i]);
        if (i < tensor->dims->size - 1) {
            printf("x");
        }
    }

    printf("\n");
}

}  // namespace

bool tflite_policy_init(void)
{
    if (is_initialised) {
        return true;
    }

    printf("TFLite model length: %u bytes\n",
           _content_aes_cmdp_lagrangian_ppo_tflite_aes_actor_int8_tflite_len);

    model = tflite::GetModel(
        _content_aes_cmdp_lagrangian_ppo_tflite_aes_actor_int8_tflite
    );
// fix---------------------------------------------------------------------------------------------------
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        printf("TFLite schema mismatch. Model=%lu Runtime=%d\n",
            (unsigned long)model->version(),
                 TFLITE_SCHEMA_VERSION);
        return false;
    }

    /*
     * Dense MLP models usually need only FullyConnected and activation/shape ops.
     * If AllocateTensors reports a missing op, we will add it here.
     */
    resolver.AddFullyConnected();
    resolver.AddRelu();
    resolver.AddReshape();
    resolver.AddQuantize();
    resolver.AddDequantize();
    resolver.AddSoftmax();
    resolver.AddLogistic();
    resolver.AddTanh();
    resolver.AddAdd();
    resolver.AddMul();

    static tflite::MicroInterpreter static_interpreter(
        model,
        resolver,
        tensor_arena,
        kTensorArenaSize
    );

    interpreter = &static_interpreter;

    TfLiteStatus allocate_status = interpreter->AllocateTensors();

    if (allocate_status != kTfLiteOk) {
        printf("TFLite AllocateTensors failed.\n");
        printf("Try increasing kTensorArenaSize or adding missing ops.\n");
        return false;
    }

    input = interpreter->input(0);
    output = interpreter->output(0);

    printf("TFLite policy initialised.\n");

    print_tensor_dims("Input", input);
    print_tensor_dims("Output", output);
//fix-----------------------------------------------------------------------------------------
    printf("Input quant: scale=%f zero_point=%ld\n",
       input->params.scale,
       (long)input->params.zero_point);

    printf("Output quant: scale=%f zero_point=%ld\n",
       output->params.scale,
       (long)output->params.zero_point);

    is_initialised = true;
    return true;
}

bool tflite_policy_predict_logits(
    float battery_level,
    float threat_score,
    int sensitivity_class,
    float logits_out[4]
)
{
    if (!is_initialised) {
        if (!tflite_policy_init()) {
            return false;
        }
    }

    if (logits_out == NULL) {
        return false;
    }

    /*
     * IMPORTANT:
     * This must match your notebook state representation.
     *
     * Assumed input:
     * state[0] = battery_level, 0.0 to 1.0
     * state[1] = threat_score, 0.0 to 1.0
     * state[2] = sensitivity_class / 3.0
     */
    float state[3];
    state[0] = battery_level;
    state[1] = threat_score;
    state[2] = (float)sensitivity_class / 3.0f;

    if (input->type == kTfLiteFloat32) {
        input->data.f[0] = state[0];
        input->data.f[1] = state[1];
        input->data.f[2] = state[2];
    } else if (input->type == kTfLiteInt8) {
        input->data.int8[0] = float_to_quant(
            state[0],
            input->params.scale,
            input->params.zero_point
        );

        input->data.int8[1] = float_to_quant(
            state[1],
            input->params.scale,
            input->params.zero_point
        );

        input->data.int8[2] = float_to_quant(
            state[2],
            input->params.scale,
            input->params.zero_point
        );
    } else {
        printf("Unsupported input tensor type: %d\n", input->type);
        return false;
    }

    TfLiteStatus invoke_status = interpreter->Invoke();

    if (invoke_status != kTfLiteOk) {
        printf("TFLite Invoke failed.\n");
        return false;
    }

    if (output->type == kTfLiteFloat32) {
        for (int i = 0; i < 4; i++) {
            logits_out[i] = output->data.f[i];
        }
    } else if (output->type == kTfLiteInt8) {
        for (int i = 0; i < 4; i++) {
            logits_out[i] = quant_to_float(
                output->data.int8[i],
                output->params.scale,
                output->params.zero_point
            );
        }
    } else {
        printf("Unsupported output tensor type: %d\n", output->type);
        return false;
    }

    return true;
}

int tflite_policy_select_round(
    float battery_level,
    float threat_score,
    int sensitivity_class
)
{
    float logits[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    bool ok = tflite_policy_predict_logits(
        battery_level,
        threat_score,
        sensitivity_class,
        logits
    );

    if (!ok) {
        /*
         * Fail-safe fallback.
         * If the model cannot run, use the deterministic minimum valid round.
         */
        return threat_adjusted_minimum_round(
            sensitivity_class,
            threat_score
        );
    }

    /*
     * This function applies the hard threat/sensitivity mask
     * and then selects argmax only among valid actions.
     */
    return select_round_from_logits(
        logits,
        sensitivity_class,
        threat_score
    );
}

void run_tflite_policy_scenario_test(void)
{
    printf("\nTFLite policy scenario test:\n");
    printf("battery,threat_band,threat_score,sensitivity,min_round,selected_round,valid,logit_7,logit_8,logit_9,logit_10\n");

    const float battery = 0.75f;
    const float threat_scores[3] = {
        0.20f,
        0.50f,
        0.90f
    };

    for (int t = 0; t < 3; t++) {
        float threat = threat_scores[t];

        for (int sens = 0; sens < 4; sens++) {
            float logits[4] = {0.0f, 0.0f, 0.0f, 0.0f};

            bool ok = tflite_policy_predict_logits(
                battery,
                threat,
                sens,
                logits
            );

            int min_round = threat_adjusted_minimum_round(
                sens,
                threat
            );

            int selected_round = min_round;

            if (ok) {
                selected_round = select_round_from_logits(
                    logits,
                    sens,
                    threat
                );
            }

            bool valid = selected_round >= min_round;

            printf("%.2f,%s,%.2f,%d,%d,%d,%d,%.5f,%.5f,%.5f,%.5f\n",
                   battery,
                   threat_band_name(threat),
                   threat,
                   sens,
                   min_round,
                   selected_round,
                   valid ? 1 : 0,
                   logits[0],
                   logits[1],
                   logits[2],
                   logits[3]);
        }
    }
}