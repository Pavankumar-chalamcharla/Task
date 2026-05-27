/**
 * @file  cchd_ble_service.c
 * @brief CCHD dual-site SpO2 custom GATT service implementation.
 *        Targets the DA1469x BLE SDK (ble_service / ble_gatts API).
 *
 * How the DA1469x GATT service framework works
 * ---------------------------------------------
 *  1.  ble_service_init()    → allocate a ble_service_t
 *  2.  ble_gatts_add_service() → register UUID, returns start handle
 *  3.  ble_gatts_add_characteristic() → add each characteristic
 *  4.  ble_gatts_register_service()   → seal the service
 *  5.  Handle ATT events in the service callback (reads / CCC writes)
 *  6.  ble_gatts_send_event() / ble_gatts_notify() to push notifications
 */

#include "cchd_ble_service.h"

#include <string.h>
#include "ble_att.h"
#include "ble_gatts.h"
#include "ble_uuid.h"
#include "osal.h"

/* ------------------------------------------------------------------ */
/*  Private service state                                               */
/* ------------------------------------------------------------------ */

struct cchd_ble_svc {
    ble_service_t   svc;               /* MUST be first member         */

    /* ATT value handles */
    uint16_t        h_pre_spo2_val;    /* preductal  value handle      */
    uint16_t        h_post_spo2_val;   /* postductal value handle      */
    uint16_t        h_status_val;      /* screening status handle      */

    /* CCC (Client Characteristic Config) handles — track subscriptions */
    uint16_t        h_pre_ccc;
    uint16_t        h_post_ccc;
    uint16_t        h_status_ccc;

    /* Last notified connection handle (single-central assumption)     */
    uint16_t        conn_idx;
};

/* ------------------------------------------------------------------ */
/*  Helpers                                                             */
/* ------------------------------------------------------------------ */

/** Convert a 16-bit Bluetooth UUID to att_uuid_t */
static inline att_uuid_t make_uuid16(uint16_t uuid16)
{
    att_uuid_t u;
    ble_uuid_create16(uuid16, &u);
    return u;
}

/* ------------------------------------------------------------------ */
/*  ATT event callback                                                  */
/* ------------------------------------------------------------------ */

static void cchd_svc_event_handler(ble_service_t *svc_base,
                                   const ble_evt_hdr_t *evt)
{
    cchd_ble_svc_t *svc = (cchd_ble_svc_t *)svc_base;

    switch (evt->evt_code) {

    case BLE_EVT_GAP_CONNECTED:
    {
        /* Remember which central connected so we can notify it */
        const ble_evt_gap_connected_t *e =
            (const ble_evt_gap_connected_t *)evt;
        svc->conn_idx = e->conn_idx;
        break;
    }

    case BLE_EVT_GAP_DISCONNECTED:
        svc->conn_idx = BLE_CONN_IDX_INVALID;
        break;

    case BLE_EVT_GATTS_READ_REQ:
    {
        /*
         * Central is doing a plain READ (not a notification).
         * We respond with whatever value was last written to the handle.
         * The SDK will automatically return the cached attribute value,
         * so we just need to confirm the read.
         */
        const ble_evt_gatts_read_req_t *e =
            (const ble_evt_gatts_read_req_t *)evt;
        ble_gatts_read_cfm(e->conn_idx, e->handle, ATT_ERROR_OK, 0, NULL);
        break;
    }

    case BLE_EVT_GATTS_WRITE_REQ:
    {
        /*
         * Central writes to a CCC descriptor to enable/disable notifications.
         * Just acknowledge; the SDK stores the value automatically.
         */
        const ble_evt_gatts_write_req_t *e =
            (const ble_evt_gatts_write_req_t *)evt;
        ble_gatts_write_cfm(e->conn_idx, e->handle, ATT_ERROR_OK);
        break;
    }

    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/*  cchd_ble_service_init                                               */
/* ------------------------------------------------------------------ */

cchd_ble_svc_t *cchd_ble_service_init(void)
{
    cchd_ble_svc_t *svc;
    att_uuid_t      uuid;
    uint16_t        h_svc;

    /* Allocate from OS heap — persists for the lifetime of the app */
    svc = OS_MALLOC(sizeof(*svc));
    OS_ASSERT(svc);
    memset(svc, 0, sizeof(*svc));
    svc->conn_idx = BLE_CONN_IDX_INVALID;

    /* ---- 1. Register the primary service ---- */
    uuid = make_uuid16(CCHD_SVC_UUID);
    ble_gatts_add_service(&uuid, GATT_SERVICE_PRIMARY, &h_svc);

    /* ---- 2. Preductal SpO2 characteristic ---- */
    {
        ble_gatts_add_characteristic_t cfg = {
            .uuid        = make_uuid16(CCHD_PRE_SPO2_UUID),
            .prop        = GATT_PROP_NOTIFY | GATT_PROP_READ,
            .perm        = ATT_PERM_READ,
            .max_len     = sizeof(cchd_spo2_payload_t),
            .flags       = GATTS_FLAG_CHAR_READ_REQ,
        };
        ble_gatts_add_characteristic(&cfg,
                                     &svc->h_pre_ccc,
                                     &svc->h_pre_spo2_val);
    }

    /* ---- 3. Postductal SpO2 characteristic ---- */
    {
        ble_gatts_add_characteristic_t cfg = {
            .uuid        = make_uuid16(CCHD_POST_SPO2_UUID),
            .prop        = GATT_PROP_NOTIFY | GATT_PROP_READ,
            .perm        = ATT_PERM_READ,
            .max_len     = sizeof(cchd_spo2_payload_t),
            .flags       = GATTS_FLAG_CHAR_READ_REQ,
        };
        ble_gatts_add_characteristic(&cfg,
                                     &svc->h_post_ccc,
                                     &svc->h_post_spo2_val);
    }

    /* ---- 4. Screening status characteristic ---- */
    {
        ble_gatts_add_characteristic_t cfg = {
            .uuid        = make_uuid16(CCHD_STATUS_UUID),
            .prop        = GATT_PROP_NOTIFY | GATT_PROP_READ,
            .perm        = ATT_PERM_READ,
            .max_len     = sizeof(uint8_t),
            .flags       = GATTS_FLAG_CHAR_READ_REQ,
        };
        ble_gatts_add_characteristic(&cfg,
                                     &svc->h_status_ccc,
                                     &svc->h_status_val);
    }

    /* ---- 5. Seal and register the service ---- */
    svc->svc.evt_handler = cchd_svc_event_handler;
    ble_gatts_register_service(&svc->svc.start_h,
                                /* pass handle pointers so SDK fills them */
                                &svc->h_pre_spo2_val,
                                &svc->h_pre_ccc,
                                &svc->h_post_spo2_val,
                                &svc->h_post_ccc,
                                &svc->h_status_val,
                                &svc->h_status_ccc,
                                0 /* sentinel */);

    ble_service_add(&svc->svc);

    return svc;
}

/* ------------------------------------------------------------------ */
/*  Notification helpers                                                */
/* ------------------------------------------------------------------ */

void cchd_ble_notify_preductal(cchd_ble_svc_t     *svc,
                                const cchd_spo2_payload_t *payload)
{
    if (svc->conn_idx == BLE_CONN_IDX_INVALID) {
        return;  /* nobody connected */
    }

    /* Update the cached attribute value (so a future READ also works) */
    ble_gatts_set_value(svc->h_pre_spo2_val,
                        sizeof(*payload),
                        (const void *)payload);

    /* Send notification if the central has subscribed */
    ble_gatts_send_event(svc->conn_idx,
                         svc->h_pre_spo2_val,
                         GATT_EVENT_NOTIFICATION,
                         sizeof(*payload),
                         (const void *)payload);
}

void cchd_ble_notify_postductal(cchd_ble_svc_t     *svc,
                                 const cchd_spo2_payload_t *payload)
{
    if (svc->conn_idx == BLE_CONN_IDX_INVALID) {
        return;
    }

    ble_gatts_set_value(svc->h_post_spo2_val,
                        sizeof(*payload),
                        (const void *)payload);

    ble_gatts_send_event(svc->conn_idx,
                         svc->h_post_spo2_val,
                         GATT_EVENT_NOTIFICATION,
                         sizeof(*payload),
                         (const void *)payload);
}

void cchd_ble_notify_status(cchd_ble_svc_t *svc, cchd_status_t status)
{
    uint8_t val = (uint8_t)status;

    if (svc->conn_idx == BLE_CONN_IDX_INVALID) {
        return;
    }

    ble_gatts_set_value(svc->h_status_val, sizeof(val), &val);

    ble_gatts_send_event(svc->conn_idx,
                         svc->h_status_val,
                         GATT_EVENT_NOTIFICATION,
                         sizeof(val),
                         &val);
}
