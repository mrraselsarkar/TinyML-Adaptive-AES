#ifndef TFLITE_POLICY_H
#define TFLITE_POLICY_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool tflite_policy_init(void);

bool tflite_policy_predict_logits(
    float battery_level,
    float threat_score,
    int sensitivity_class,
    float logits_out[4]
);

int tflite_policy_select_round(
    float battery_level,
    float threat_score,
    int sensitivity_class
);

void run_tflite_policy_scenario_test(void);

#ifdef __cplusplus
}
#endif

#endif