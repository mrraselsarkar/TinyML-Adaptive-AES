#include "aes_context_key.h"

#include <stdio.h>
#include <string.h>

#include "mbedtls/md.h"

/*
 * Demo master key.
 *
 * IMPORTANT:
 * For the research prototype this is fine.
 * For real deployment, this must come from secure storage,
 * secure provisioning, eFuse, NVS encryption, or a key agreement protocol.
 */
static const uint8_t MASTER_KEY[32] = {
    0x10, 0x21, 0x32, 0x43,
    0x54, 0x65, 0x76, 0x87,
    0x98, 0xA9, 0xBA, 0xCB,
    0xDC, 0xED, 0xFE, 0x0F,

    0x1A, 0x2B, 0x3C, 0x4D,
    0x5E, 0x6F, 0x70, 0x81,
    0x92, 0xA3, 0xB4, 0xC5,
    0xD6, 0xE7, 0xF8, 0x09
};

void derive_aes_key_for_context(
    uint8_t selected_round,
    uint8_t sensitivity_class,
    uint8_t aes_key_out[16]
)
{
    /*
     * Domain-separated label.
     *
     * This prevents the same AES key from being reused across:
     * - different round counts
     * - different sensitivity classes
     */
    char context_label[64];

    snprintf(
        context_label,
        sizeof(context_label),
        "AES-CTX|round=%u|class=%u",
        (unsigned int)selected_round,
        (unsigned int)sensitivity_class
    );

    uint8_t hmac_output[32];
    memset(hmac_output, 0, sizeof(hmac_output));

    const mbedtls_md_info_t *md_info =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);

    if (md_info == NULL) {
        /*
         * Fail-closed fallback.
         * In normal ESP-IDF builds this should not happen.
         */
        memset(aes_key_out, 0, 16);
        return;
    }

    int ret = mbedtls_md_hmac(
        md_info,
        MASTER_KEY,
        sizeof(MASTER_KEY),
        (const unsigned char *)context_label,
        strlen(context_label),
        hmac_output
    );

    if (ret != 0) {
        /*
         * Fail-closed fallback.
         * Do not silently use the master key directly.
         */
        memset(aes_key_out, 0, 16);
        return;
    }

    /*
     * AES-128 key = first 16 bytes of HMAC-SHA256 output.
     */
    memcpy(aes_key_out, hmac_output, 16);
}