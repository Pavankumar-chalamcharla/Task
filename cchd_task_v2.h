/**
 * @file  cchd_task.h  (v2)
 * @brief FreeRTOS task — dual AFE4400 + stable SpO2 + full CCHD flowchart.
 *
 * API change from v1
 * ------------------
 *  cchd_task_start() now takes a `round` parameter:
 *    round = 1  →  Pulse Ox #1  (first attempt)
 *    round = 2  →  Pulse Ox #2  (retest, started by the app 1 hour later)
 *
 * Typical call sequence in your main BLE app task
 * ------------------------------------------------
 *
 *   cchd_ble_svc_t *svc = cchd_ble_service_init();
 *
 *   // --- Round 1 ---
 *   cchd_task_start(svc, 1);
 *   // The task runs for 2 minutes, then sends PASS / FAIL / RETEST via BLE.
 *   // If you receive RETEST, wait 1 hour and then:
 *
 *   // --- Round 2 ---
 *   cchd_task_start(svc, 2);
 *   // The task runs another 2 minutes, then sends PASS or FAIL (never RETEST).
 */

#ifndef CCHD_TASK_H
#define CCHD_TASK_H

#include <stdint.h>
#include "cchd_ble_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Create and start the CCHD screening task.
 *
 * @param svc    BLE service handle from cchd_ble_service_init().
 * @param round  1 for first attempt, 2 for the one-hour retest.
 */
void cchd_task_start(cchd_ble_svc_t *svc, uint8_t round);

#ifdef __cplusplus
}
#endif

#endif /* CCHD_TASK_H */
