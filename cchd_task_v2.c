/**
 * @file  cchd_task.c  (v2 — stable SpO2 + full AAP/AHA flowchart)
 *
 * ── What changed from v1 ──────────────────────────────────────────────
 *
 *  1. STABLE SpO2 SELECTION (new cchd_stable_spo2 module)
 *     - Every valid SpO2 reading is pushed into a per-sensor buffer.
 *     - At the end of each 2-minute window, find_stable_spo2() scans
 *       the buffer for the LONGEST cluster of consecutive readings
 *       where no adjacent pair differs by more than 1.5 %.
 *     - The integer average of that cluster is the "stable SpO2" used
 *       for the CCHD decision — not just the latest raw reading.
 *
 *  2. FULL CCHD FLOWCHART (matches the uploaded AAP/AHA diagram)
 *
 *     Round 1 — Pulse Ox #1 (2-minute acquisition window)
 *     ├── Either site < 90 %                      → FAIL  immediately
 *     ├── Both sites ≥ 95 %  AND  |diff| ≤ 3 %   → PASS
 *     └── Otherwise (90–94 %, or diff > 3 %)      → RETEST in 1 hour
 *
 *     Round 2 — Pulse Ox #2 (another 2-minute window, 1 h later*)
 *     ├── Either site < 90 %                      → FAIL
 *     ├── Both sites ≥ 95 %  AND  |diff| ≤ 3 %   → PASS
 *     └── Otherwise                               → FAIL (final)
 *
 *     *The 1-hour wait is managed outside this task; the caller
 *      calls cchd_task_start() again for round 2.
 *      cchd_task_start() accepts a `round` parameter (1 or 2).
 *
 *  3. IMMEDIATE FAIL shortcut still works:
 *     If any single raw reading is < 90 % the task stops immediately
 *     and broadcasts CCHD_STATUS_FAIL without waiting for the window.
 *
 * ── Platform configuration ───────────────────────────────────────────
 *  Edit the four #define lines in the BOARD-SPECIFIC section below.
 */

#include "cchd_task.h"
#include "cchd_stable_spo2.h"
#include "protocentral_afe44xx.h"

#include "osal.h"
#include "ad_spi.h"
#include <string.h>
#include <stdint.h>

/* ------------------------------------------------------------------ */
/*  !! BOARD-SPECIFIC: adjust to your schematic !!                     */
/* ------------------------------------------------------------------ */

extern ad_spi_controller_conf_t AFE_PRE_SPI_CONF;
extern ad_spi_controller_conf_t AFE_POST_SPI_CONF;

#define AFE_PRE_PWDN_PORT   HW_GPIO_PORT_0
#define AFE_PRE_PWDN_PIN    HW_GPIO_PIN_24

#define AFE_POST_PWDN_PORT  HW_GPIO_PORT_0
#define AFE_POST_PWDN_PIN   HW_GPIO_PIN_25

/* ------------------------------------------------------------------ */
/*  Task tunables                                                       */
/* ------------------------------------------------------------------ */

#define CCHD_SCREEN_DURATION_MS     (120000)   /* 2-minute window        */
#define CCHD_TASK_STACK_WORDS       (640)
#define CCHD_TASK_PRIORITY          (OS_TASK_PRIORITY_NORMAL)

/* Threshold constants — match the AAP/AHA flowchart exactly */
#define CCHD_FAIL_THRESHOLD         90         /* < 90 % → immediate FAIL */
#define CCHD_PASS_THRESHOLD         95         /* ≥ 95 % needed for PASS  */
#define CCHD_MAX_SITE_DIFF          3          /* |pre - post| ≤ 3 %      */

/* ------------------------------------------------------------------ */
/*  CCHD verdict evaluation (pure function)                             */
/*                                                                      */
/*  Implements the decision diamond from the flowchart image:           */
/*                                                                      */
/*   1. Either site < 90 %            → FAIL                           */
/*   2. Both ≥ 95 % AND |diff| ≤ 3 % → PASS                           */
/*   3. Both > 90 %  AND |diff| > 3 % → RETEST  (diff too large)      */
/*   4. 90–94 % range at either site  → RETEST  (borderline)           */
/* ------------------------------------------------------------------ */

static cchd_status_t cchd_evaluate(uint8_t pre_spo2, uint8_t post_spo2)
{
    /* Step 1: immediate FAIL */
    if (pre_spo2 < CCHD_FAIL_THRESHOLD || post_spo2 < CCHD_FAIL_THRESHOLD) {
        return CCHD_STATUS_FAIL;
    }

    /* Compute absolute site difference */
    uint8_t diff = (pre_spo2 > post_spo2)
                 ? (pre_spo2 - post_spo2)
                 : (post_spo2 - pre_spo2);

    /*
     * Step 2: PASS
     * Both sites must be ≥ 95 % AND the inter-site difference ≤ 3 %.
     * Note: even if both sites = 97 %, a diff of 4 % is NOT a pass.
     */
    if (pre_spo2  >= CCHD_PASS_THRESHOLD &&
        post_spo2 >= CCHD_PASS_THRESHOLD &&
        diff      <= CCHD_MAX_SITE_DIFF)
    {
        return CCHD_STATUS_PASS;
    }

    /*
     * Step 3 & 4: RETEST
     * Covers:
     *   - Both values 90–94 % (below pass threshold, above fail)
     *   - One or both values ≥ 95 % but diff > 3 %
     *     (e.g. pre = 97 %, post = 93 % — diff = 4 % → RETEST)
     */
    return CCHD_STATUS_RETEST;
}

/* ------------------------------------------------------------------ */
/*  Task state                                                          */
/* ------------------------------------------------------------------ */

static OS_TASK         cchd_task_handle = NULL;
static cchd_ble_svc_t *g_svc            = NULL;
static uint8_t         g_round          = 1;   /* 1 = first, 2 = retest */

static AFE44XX      afe_pre;
static AFE44XX      afe_post;

static afe44xx_data raw_pre;
static afe44xx_data raw_post;

/* One buffer per site to accumulate readings over the 2-minute window */
static spo2_buffer_t buf_pre;
static spo2_buffer_t buf_post;

/* ------------------------------------------------------------------ */
/*  Main task function                                                  */
/* ------------------------------------------------------------------ */

static void cchd_task_fn(void *pvParameters)
{
    (void)pvParameters;

    /* ---- 1. Clear buffers for this round ---- */
    spo2_buffer_clear(&buf_pre);
    spo2_buffer_clear(&buf_post);
    memset(&raw_pre,  0, sizeof(raw_pre));
    memset(&raw_post, 0, sizeof(raw_post));

    /* ---- 2. Initialise both AFE4400 sensors ---- */
    afe_pre.spi_dev_conf  = &AFE_PRE_SPI_CONF;
    afe_pre.pwdn_port     = AFE_PRE_PWDN_PORT;
    afe_pre.pwdn_pin      = AFE_PRE_PWDN_PIN;

    afe_post.spi_dev_conf = &AFE_POST_SPI_CONF;
    afe_post.pwdn_port    = AFE_POST_PWDN_PORT;
    afe_post.pwdn_pin     = AFE_POST_PWDN_PIN;

    AFE44XX_init(&afe_pre);
    AFE44XX_init(&afe_post);

    /* ---- 3. Announce screening start ---- */
    cchd_ble_notify_status(g_svc, CCHD_STATUS_RUNNING);

    /* ---- 4. 2-minute acquisition loop ---- */
    OS_TICK_TIME t_start = OS_GET_TICK_COUNT();
    OS_TICK_TIME t_end   = t_start + OS_MS_2_TICKS(CCHD_SCREEN_DURATION_MS);

    bool immediate_fail = false;

    while (OS_GET_TICK_COUNT() < t_end && !immediate_fail)
    {
        /* ── Preductal sensor ── */
        AFE44XX_get_data(&afe_pre, &raw_pre);

        if (raw_pre.buffer_count_overflow)
        {
            raw_pre.buffer_count_overflow = false;

            uint8_t spo2_val = (uint8_t)raw_pre.spo2;

            /* Transmit raw reading over BLE immediately */
            cchd_spo2_payload_t pld;
            pld.spo2       = spo2_val;
            pld.heart_rate = (uint8_t)raw_pre.heart_rate;
            pld.valid      = (spo2_val > 0) ? 1 : 0;
            cchd_ble_notify_preductal(g_svc, &pld);

            if (pld.valid)
            {
                /*
                 * IMMEDIATE FAIL CHECK:
                 * Any single reading < 90 % → stop the screening now.
                 * Do NOT push this value into the stable cluster buffer
                 * as it would corrupt the cluster analysis.
                 */
                if (spo2_val < CCHD_FAIL_THRESHOLD) {
                    cchd_ble_notify_status(g_svc, CCHD_STATUS_FAIL);
                    immediate_fail = true;
                    break;
                }

                /* Accumulate into stable-cluster buffer */
                spo2_buffer_push(&buf_pre, spo2_val);
            }
        }

        /* ── Postductal sensor ── */
        AFE44XX_get_data(&afe_post, &raw_post);

        if (raw_post.buffer_count_overflow)
        {
            raw_post.buffer_count_overflow = false;

            uint8_t spo2_val = (uint8_t)raw_post.spo2;

            cchd_spo2_payload_t pld;
            pld.spo2       = spo2_val;
            pld.heart_rate = (uint8_t)raw_post.heart_rate;
            pld.valid      = (spo2_val > 0) ? 1 : 0;
            cchd_ble_notify_postductal(g_svc, &pld);

            if (pld.valid)
            {
                if (spo2_val < CCHD_FAIL_THRESHOLD) {
                    cchd_ble_notify_status(g_svc, CCHD_STATUS_FAIL);
                    immediate_fail = true;
                    break;
                }

                spo2_buffer_push(&buf_post, spo2_val);
            }
        }

        OS_DELAY_MS(1);
    }

    if (immediate_fail) {
        goto task_done;
    }

    /* ---- 5. 2-minute window closed → compute stable SpO2 values ---- */

    stable_spo2_result_t stable_pre  = find_stable_spo2(&buf_pre);
    stable_spo2_result_t stable_post = find_stable_spo2(&buf_post);

    /*
     * If either sensor returned insufficient stable data, we cannot
     * make a valid CCHD judgement → force RETEST.
     * This handles cases like a baby moving its hand/foot throughout
     * the entire window (no stable cluster formed).
     */
    if (!stable_pre.valid || !stable_post.valid)
    {
        cchd_ble_notify_status(g_svc, CCHD_STATUS_RETEST);
        goto task_done;
    }

    /* ---- 6. Evaluate CCHD verdict ---- */
    {
        cchd_status_t verdict = cchd_evaluate(stable_pre.stable_spo2,
                                              stable_post.stable_spo2);

        /*
         * Round 2 (retest) special rule from the flowchart:
         * If the second Pulse Ox also falls into the borderline range,
         * the protocol says FAIL — not a third retest.
         */
        if (g_round >= 2 && verdict == CCHD_STATUS_RETEST) {
            verdict = CCHD_STATUS_FAIL;
        }

        /*
         * Transmit one final reading to the peer with the *stable*
         * averaged values so the display app can show "official" numbers.
         */
        cchd_spo2_payload_t final_pre_pld = {
            .spo2       = stable_pre.stable_spo2,
            .heart_rate = (uint8_t)raw_pre.heart_rate,
            .valid      = 1,
        };
        cchd_spo2_payload_t final_post_pld = {
            .spo2       = stable_post.stable_spo2,
            .heart_rate = (uint8_t)raw_post.heart_rate,
            .valid      = 1,
        };
        cchd_ble_notify_preductal (g_svc, &final_pre_pld);
        cchd_ble_notify_postductal(g_svc, &final_post_pld);

        /* Broadcast the final verdict */
        cchd_ble_notify_status(g_svc, verdict);
    }

task_done:
    cchd_task_handle = NULL;
    OS_TASK_DELETE(NULL);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                          */
/* ------------------------------------------------------------------ */

void cchd_task_start(cchd_ble_svc_t *svc, uint8_t round)
{
    OS_ASSERT(svc   != NULL);
    OS_ASSERT(round == 1 || round == 2);
    OS_ASSERT(cchd_task_handle == NULL);   /* prevent double-start    */

    g_svc   = svc;
    g_round = round;

    OS_TASK_CREATE("CCHDTask",
                   cchd_task_fn,
                   NULL,
                   CCHD_TASK_STACK_WORDS * sizeof(StackType_t),
                   CCHD_TASK_PRIORITY,
                   cchd_task_handle);

    OS_ASSERT(cchd_task_handle != NULL);
}
