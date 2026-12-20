#include "rl_mask.h"

#include <stdio.h>
#include <math.h>

const int AES_ROUNDS_C[AES_ACTION_COUNT] = {7, 8, 9, 10};

const char *threat_band_name(float threat_score)
{
    if (threat_score <= 0.3f) {
        return "low";
    }

    if (threat_score <= 0.7f) {
        return "medium";
    }

    return "high";
}

int threat_adjusted_minimum_round(
    int sensitivity_class,
    float threat_score
)
{
    int min_round = 10;

    switch (sensitivity_class) {
        case 0:
            min_round = 7;
            break;
        case 1:
            min_round = 8;
            break;
        case 2:
            min_round = 9;
            break;
        case 3:
            min_round = 10;
            break;
        default:
            min_round = 10;
            break;
    }

    /*
     * Threat-aware strengthening.
     */
    if (threat_score > 0.3f && threat_score <= 0.7f) {
        if (min_round < 8) {
            min_round = 8;
        }
    }

    if (threat_score > 0.7f) {
        if (min_round < 9) {
            min_round = 9;
        }

        /*
         * High sensitivity under high threat requires 10 rounds.
         */
        if (sensitivity_class == 2) {
            min_round = 10;
        }
    }

    /*
     * Critical sensitivity always requires 10 rounds.
     */
    if (sensitivity_class == 3) {
        min_round = 10;
    }

    return min_round;
}

void build_action_mask(
    int sensitivity_class,
    float threat_score,
    bool mask[AES_ACTION_COUNT]
)
{
    int min_round = threat_adjusted_minimum_round(
        sensitivity_class,
        threat_score
    );

    for (int i = 0; i < AES_ACTION_COUNT; i++) {
        mask[i] = AES_ROUNDS_C[i] >= min_round;
    }
}

int select_round_from_logits(
    const float logits[AES_ACTION_COUNT],
    int sensitivity_class,
    float threat_score
)
{
    bool mask[AES_ACTION_COUNT];
    build_action_mask(sensitivity_class, threat_score, mask);

    float best_logit = -INFINITY;
    int best_index = 0;

    for (int i = 0; i < AES_ACTION_COUNT; i++) {
        if (!mask[i]) {
            continue;
        }

        if (logits[i] > best_logit) {
            best_logit = logits[i];
            best_index = i;
        }
    }

    return AES_ROUNDS_C[best_index];
}

void run_mask_scenario_test(void)
{
    /*
     * Representative logits that prefer lower rounds if allowed.
     * This helps verify that the mask, not the logits, enforces safety.
     */
    const float logits[AES_ACTION_COUNT] = {
        4.0f, 3.0f, 2.0f, 1.0f
    };

    const float threat_scores[3] = {
        0.2f, 0.5f, 0.9f
    };

    printf("\nThreat-aware mask scenario test:\n");
    printf("threat_band,threat_score,sensitivity,min_round,selected_round,mask_7,mask_8,mask_9,mask_10\n");

    for (int t = 0; t < 3; t++) {
        float threat = threat_scores[t];

        for (int sens = 0; sens < 4; sens++) {
            bool mask[AES_ACTION_COUNT];
            build_action_mask(sens, threat, mask);

            int min_round = threat_adjusted_minimum_round(sens, threat);
            int selected_round = select_round_from_logits(logits, sens, threat);

            printf(
                "%s,%.2f,%d,%d,%d,%d,%d,%d,%d\n",
                threat_band_name(threat),
                threat,
                sens,
                min_round,
                selected_round,
                mask[0] ? 1 : 0,
                mask[1] ? 1 : 0,
                mask[2] ? 1 : 0,
                mask[3] ? 1 : 0
            );
        }
    }
}