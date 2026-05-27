/**
 * @file  cchd_stable_spo2.c
 * @brief Stable SpO2 cluster detection — implementation.
 *
 * Detailed example
 * ----------------
 *  Readings:  96, 97, 96, 97, 95, 92, 96, 97, 97, 96, 97, 96, 97
 *  Diffs   :     +1  -1  +1  -2  -3  +4  +1   0  -1  +1  -1  +1
 *  Clusters (tol 1.5):
 *    [0..4]  → 96,97,96,97,95  length 5  (all diffs ≤1 ✓)
 *    gap at index 5 (diff = -3)
 *    gap at index 6 (diff = +4)
 *    [6..12] → 96,97,97,96,97,96,97  length 7  ← BEST CLUSTER
 *
 *  Average of best cluster:
 *    (96+97+97+96+97+96+97) / 7 = 676 / 7 = 96.57 → rounds to 97
 *
 *  stable_spo2 = 97,  cluster_size = 7,  valid = true
 */

#include "cchd_stable_spo2.h"

#include <string.h>
#include <math.h>      /* fabsf */

/* ------------------------------------------------------------------ */

void spo2_buffer_clear(spo2_buffer_t *buf)
{
    memset(buf->readings, 0, sizeof(buf->readings));
    buf->count = 0;
}

/* ------------------------------------------------------------------ */

void spo2_buffer_push(spo2_buffer_t *buf, uint8_t value)
{
    if (buf->count < SPO2_BUFFER_MAX) {
        /* Buffer not yet full — just append */
        buf->readings[buf->count++] = value;
    } else {
        /*
         * Buffer full — drop the oldest reading by shifting left.
         * memmove is safe for overlapping regions.
         * This keeps the buffer a true sliding window.
         */
        memmove(&buf->readings[0],
                &buf->readings[1],
                SPO2_BUFFER_MAX - 1);
        buf->readings[SPO2_BUFFER_MAX - 1] = value;
        /* count stays at SPO2_BUFFER_MAX */
    }
}

/* ------------------------------------------------------------------ */

stable_spo2_result_t find_stable_spo2(const spo2_buffer_t *buf)
{
    stable_spo2_result_t result = {
        .stable_spo2       = 0,
        .cluster_size      = 0,
        .cluster_start_idx = 0,
        .valid             = false,
    };

    if (buf->count == 0) {
        return result;    /* nothing in buffer */
    }

    /* -------------------------------------------------------------- */
    /*  1. Find the longest stable cluster                             */
    /* -------------------------------------------------------------- */

    uint8_t best_start  = 0;
    uint8_t best_len    = 1;

    uint8_t cur_start   = 0;
    uint8_t cur_len     = 1;

    for (uint8_t i = 1; i < buf->count; i++)
    {
        float diff = fabsf((float)buf->readings[i] -
                           (float)buf->readings[i - 1]);

        if (diff <= SPO2_STABILITY_TOL)
        {
            /* This reading continues the current stable run */
            cur_len++;

            if (cur_len > best_len) {
                best_len   = cur_len;
                best_start = cur_start;
            }
        }
        else
        {
            /* Break — start a fresh candidate cluster at position i */
            cur_start = i;
            cur_len   = 1;
        }
    }

    /* -------------------------------------------------------------- */
    /*  2. Require a minimum cluster size                              */
    /* -------------------------------------------------------------- */

    if (best_len < SPO2_MIN_CLUSTER_SIZE) {
        /*
         * The signal was too noisy throughout the window.
         * Return invalid so the caller can decide to extend the window
         * or mark the reading as unreliable.
         */
        result.cluster_size      = best_len;
        result.cluster_start_idx = best_start;
        result.valid             = false;
        return result;
    }

    /* -------------------------------------------------------------- */
    /*  3. Average the best cluster (integer rounding)                 */
    /* -------------------------------------------------------------- */

    uint32_t sum = 0;
    for (uint8_t i = best_start; i < (best_start + best_len); i++) {
        sum += buf->readings[i];
    }

    /*
     * Round to nearest integer.
     * e.g. 676 / 7 = 96.57 → 97
     *      660 / 7 = 94.28 → 94
     */
    result.stable_spo2       = (uint8_t)((sum + best_len / 2) / best_len);
    result.cluster_size      = best_len;
    result.cluster_start_idx = best_start;
    result.valid             = true;

    return result;
}
