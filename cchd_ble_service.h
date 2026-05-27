/**
 * @file  cchd_ble_service.h
 * @brief Custom BLE GATT service for CCHD (Critical Congenital Heart Disease)
 *        dual-site pulse-oximetry screening.
 *
 * Service UUID  : 0xAB00  (16-bit, for simplicity — swap for 128-bit in production)
 *
 * Characteristics
 * ---------------
 *  0xAB01  PREDUCTAL_SPO2   NOTIFY | READ   3 bytes  { spo2 %, hr bpm, valid flag }
 *  0xAB02  POSTDUCTAL_SPO2  NOTIFY | READ   3 bytes  { spo2 %, hr bpm, valid flag }
 *  0xAB03  SCREEN_STATUS    NOTIFY | READ   1 byte   { cchd_status_t }
 *
 * cchd_status_t values
 * --------------------
 *  0x00  IDLE
 *  0x01  RUNNING
 *  0x02  PASS      preductal ≥95%, postductal ≥95%, |diff| ≤3%
 *  0x03  FAIL      any reading <90% (immediate) or 3 retests failed
 *  0x04  RETEST    borderline — retry up to 3×
 */

#ifndef CCHD_BLE_SERVICE_H
#define CCHD_BLE_SERVICE_H

#include <stdint.h>
#include <stdbool.h>
#include "ble_service.h"   /* DA1469x SDK */

/* ------------------------------------------------------------------ */
/*  UUIDs                                                               */
/* ------------------------------------------------------------------ */
#define CCHD_SVC_UUID           0xAB00
#define CCHD_PRE_SPO2_UUID      0xAB01   /* preductal  (right hand)  */
#define CCHD_POST_SPO2_UUID     0xAB02   /* postductal (foot)        */
#define CCHD_STATUS_UUID        0xAB03

/* ------------------------------------------------------------------ */
/*  Payload types                                                       */
/* ------------------------------------------------------------------ */

/** 3-byte payload sent in every SpO2 notification */
typedef struct __attribute__((packed)) {
    uint8_t  spo2;          /* SpO2 percentage  0-100             */
    uint8_t  heart_rate;    /* beats per minute                    */
    uint8_t  valid;         /* 1 = algorithm says reading is valid */
} cchd_spo2_payload_t;

/** Screening result broadcast on CCHD_STATUS_UUID */
typedef enum {
    CCHD_STATUS_IDLE    = 0x00,
    CCHD_STATUS_RUNNING = 0x01,
    CCHD_STATUS_PASS    = 0x02,
    CCHD_STATUS_FAIL    = 0x03,
    CCHD_STATUS_RETEST  = 0x04,
} cchd_status_t;

/* ------------------------------------------------------------------ */
/*  Service handle (opaque)                                             */
/* ------------------------------------------------------------------ */
typedef struct cchd_ble_svc cchd_ble_svc_t;

/* ------------------------------------------------------------------ */
/*  API                                                                 */
/* ------------------------------------------------------------------ */
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  Register the CCHD GATT service with the BLE stack.
 *         Call once, inside the BLE task / application start-up,
 *         before advertising begins.
 * @return Pointer to the opaque service handle (pass to notify fns).
 */
cchd_ble_svc_t *cchd_ble_service_init(void);

/**
 * @brief  Notify all subscribed centrals with a new preductal SpO2 reading.
 * @param svc     Handle returned by cchd_ble_service_init().
 * @param payload Populated cchd_spo2_payload_t.
 */
void cchd_ble_notify_preductal (cchd_ble_svc_t *svc, const cchd_spo2_payload_t *payload);

/**
 * @brief  Notify all subscribed centrals with a new postductal SpO2 reading.
 */
void cchd_ble_notify_postductal(cchd_ble_svc_t *svc, const cchd_spo2_payload_t *payload);

/**
 * @brief  Notify all subscribed centrals with the current screening status.
 */
void cchd_ble_notify_status    (cchd_ble_svc_t *svc, cchd_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* CCHD_BLE_SERVICE_H */
