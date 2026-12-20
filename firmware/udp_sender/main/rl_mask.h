#ifndef RL_MASK_H
#define RL_MASK_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AES_ACTION_COUNT 4

extern const int AES_ROUNDS_C[AES_ACTION_COUNT];

const char *threat_band_name(float threat_score);

int threat_adjusted_minimum_round(
    int sensitivity_class,
    float threat_score
);

void build_action_mask(
    int sensitivity_class,
    float threat_score,
    bool mask[AES_ACTION_COUNT]
);

int select_round_from_logits(
    const float logits[AES_ACTION_COUNT],
    int sensitivity_class,
    float threat_score
);

void run_mask_scenario_test(void);

#ifdef __cplusplus
}
#endif

#endif