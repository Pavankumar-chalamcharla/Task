/**
 * @file  cchd_stable_spo2.h
 * @brief Stable SpO2 extraction from a stream of periodic readings.
 *
 * Problem
 * -------
 *  The SpO2 algorithm emits one new value every ~4 s (100 samples at
 *  25 Hz decimation rate).  Motion, poor perfusion, or signal noise can
 *  produce outlier values interspersed with the true physiological SpO2.
 *
 *  Instead of using a single snapshot, this module finds the LONGEST
 *  consecutive run ("cluster") of readings where no two adjacent values
 *  differ by more than SPO2_STABILITY_TOL (1.5 %).
 *  That cluster is averaged to produce a single stable SpO2 value.
 *
 * Why 1.5 % tolerance?
 * --------------------
 *  SpO2 is reported as integer percentages.  A tolerance of 1.5 means
 *  readings that differ by only 1 % (e.g. 96 → 97) are treated as the
 *  same stable state, while a jump of 2 % (e.g. 96 → 98) breaks the
 *  cluster.  This mirrors clinical expectation: normal beat-to-beat
 *  variation is ≤ 1 %, so genuine instability shows as ≥ 2 % swings.
 *
 * Usage
 * -----
 *  // While readings arrive:
 *  spo2_buffer_push(&buf_pre, new_spo2_value);
 *
 *  // When ready to compute:
 *  stable_spo2_result_t res = find_stable_spo2(&buf_pre);
 *  if (res.valid) {
 *      use(res.stable_spo2);   // averaged, integer %
 *  }
 */

#ifndef CCHD_STABLE_SPO2_H
#define CCHD_STABLE_SPO2_H

#include <stdint.h>
#include <stdbool.h>

/* ------------------------------------------------------------------ */
/*  Tunables                                                            */
/* ------------------------------------------------------------------ */

/**
 * Maximum number of SpO2 readings stored per sensor.
 * At one reading every ~4 s and a 120-s window: 30 readings minimum.
 * 40 gives headroom for slightly faster delivery.
 */
#define SPO2_BUFFER_MAX       40

/**
 * Two consecutive readings are considered "the same stable state"
 * if their absolute difference is ≤ this value (in SpO2 %).
 */
#define SPO2_STABILITY_TOL    1.5f

/**
 * A cluster must have at least this many readings to be trusted.
 * Fewer than 3 consecutive stable readings (~12 s) is too brief.
 */
#define SPO2_MIN_CLUSTER_SIZE 3

/* ------------------------------------------------------------------ */
/*  Types                                                               */
/* ------------------------------------------------------------------ */

/** FIFO buffer that accumulates SpO2 readings from one sensor site. */
typedef struct {
    uint8_t readings[SPO2_BUFFER_MAX];
    uint8_t count;              /* number of valid entries (0 … SPO2_BUFFER_MAX) */
} spo2_buffer_t;

/** Output of the stable-cluster analysis. */
typedef struct {
    uint8_t stable_spo2;        /* integer % average of the best cluster      */
    uint8_t cluster_size;       /* how many readings are in that cluster       */
    uint8_t cluster_start_idx;  /* index of first reading in the cluster       */
    bool    valid;              /* false → not enough data / no stable cluster */
} stable_spo2_result_t;

/* ------------------------------------------------------------------ */
/*  API                                                                 */
/* ------------------------------------------------------------------ */
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Append a new SpO2 reading to the buffer.
 *         If the buffer is full the oldest value is discarded (FIFO).
 *
 * @param buf    Pointer to the site's spo2_buffer_t.
 * @param value  SpO2 percentage (0–100).
 */
void spo2_buffer_push(spo2_buffer_t *buf, uint8_t value);

/**
 * @brief  Analyse the buffer and extract the most stable SpO2 value.
 *
 * Algorithm
 * ---------
 *  1. Scan the readings array for consecutive runs where
 *       |readings[i] - readings[i-1]| <= SPO2_STABILITY_TOL
 *  2. Track the longest such run (the "best cluster").
 *  3. Compute the integer average of that cluster.
 *  4. Mark result.valid = false if the best cluster is shorter than
 *     SPO2_MIN_CLUSTER_SIZE (not enough stable data).
 *
 * @param buf  Pointer to a populated spo2_buffer_t.
 * @return     stable_spo2_result_t with the averaged stable SpO2.
 */
stable_spo2_result_t find_stable_spo2(const spo2_buffer_t *buf);

/**
 * @brief  Reset a buffer to empty (call at start of each screening round).
 */
void spo2_buffer_clear(spo2_buffer_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* CCHD_STABLE_SPO2_H */
