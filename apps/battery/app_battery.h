/***************************************************************************
 *
 * Copyright 2015-2019 BES.
 * All rights reserved. All unpublished rights reserved.
 *
 * No part of this work may be used or reproduced in any form or by any
 * means, or stored in a database or retrieval system, without prior written
 * permission of BES.
 *
 * Use of this work is governed by a license granted by BES.
 * This work contains confidential and proprietary information of
 * BES. which is protected by copyright, trade secret,
 * trademark and other intellectual property rights.
 *
 ****************************************************************************/
#ifndef __APP_BATTERY_H__
#define __APP_BATTERY_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* NTT low-battery prompt scheduler; same build gate in both modules. */
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM) && defined(IBRT) && defined(APP_BATTERY_ENABLE) && defined(IS_BES_BATTERY_MANAGER_ENABLED) && defined(MEDIA_PLAYER_SUPPORT)
#define NTT_LOW_BAT_PROMPT_SYNC_ENABLED 1
void ntt_low_bat_prompt_peer_rx(uint16_t state);
#endif


#define APP_BATTERY_LEVEL_MIN (0)

#ifdef __INTERCONNECTION__
#define APP_BATTERY_LEVEL_MAX (100)
#define APP_BATTERY_DEFAULT_INFO 0xE4

typedef struct
{
    uint8_t chargingStatus : 1;
    uint8_t batteryLevel : 7;
}APP_BATTERY_INFO_T;

uint8_t* app_battery_get_mobile_support_self_defined_command_p(void);
#else // #ifdef __INTERCONNECTION__
#define APP_BATTERY_LEVEL_MAX (100)//(9)
#endif // #ifdef __INTERCONNECTION__

#define APP_BATTERY_LEVEL_NUM (APP_BATTERY_LEVEL_MAX-APP_BATTERY_LEVEL_MIN+1)

enum APP_BATTERY_STATUS_T {
    APP_BATTERY_STATUS_NORMAL,
    APP_BATTERY_STATUS_CHARGING,
    APP_BATTERY_STATUS_OVERVOLT,
    APP_BATTERY_STATUS_UNDERVOLT,
    APP_BATTERY_STATUS_PDVOLT,
    APP_BATTERY_STATUS_PLUGINOUT,
    APP_BATTERY_STATUS_INVALID,

    APP_BATTERY_STATUS_QTY
};

#define APP_BATTERY_OPEN_MODE_INVALID        (-1)
#define APP_BATTERY_OPEN_MODE_NORMAL         (0)
#define APP_BATTERY_OPEN_MODE_CHARGING       (1)
#define APP_BATTERY_OPEN_MODE_CHARGING_PWRON (2)

typedef uint16_t APP_BATTERY_MV_T;

enum APP_BATTERY_CHARGER_T
{
    APP_BATTERY_CHARGER_PLUGOUT = 0,
    APP_BATTERY_CHARGER_PLUGIN,
    APP_BATTERY_CHARGER_QTY,
};

union APP_BATTERY_MSG_PRAMS{
    APP_BATTERY_MV_T volt;
    enum APP_BATTERY_CHARGER_T charger;
    uint32_t prams;
};

typedef void (*APP_BATTERY_CB_T)(APP_BATTERY_MV_T currvolt, uint8_t currlevel,enum APP_BATTERY_STATUS_T curstatus,uint32_t status,  union APP_BATTERY_MSG_PRAMS prams);


int app_battery_get_info(APP_BATTERY_MV_T *currvolt, uint8_t *currlevel, enum APP_BATTERY_STATUS_T *status);

/**
 * Battery App owns its own context where it will periodically update the
 * battery level and state. Makes sense for it to act as a Model and publish
 * battery change events to any interested users.
 *
 * Note: Callback will execute out of BES "App Thread" context.
 *
 * TODO: ideally implemented as proper observer pattern with support for multiple
 *       listeners
 *
 * Returns
 *  - 0: On success
 *  - 1: If registration failed
 */
int app_battery_register(APP_BATTERY_CB_T user_cb);

int app_battery_open(void);

int app_battery_start(void);

int app_battery_stop(void);

int app_battery_close(void);

int app_battery_charger_indication_open(void);

int8_t app_battery_current_level(void);

int8_t app_battery_is_charging(void);

int ntc_capture_open(void);

int ntc_capture_start(void);
void ntt_case_poweroff_cancel(void);
void ntt_case_poweroff_enable(void);

void app_battery_opened_callback(void);
uint8_t app_battery_get_display_percent(void);
uint8_t app_battery_get_percent(void);
/* Rounded APP-only percentage, with the 4100mV display endpoint. */
uint8_t app_battery_get_app_percent(void);
uint8_t app_battery_get_precise_percent(void);
bool app_battery_is_measurement_valid(void);
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM) && defined(IBRT) && defined(APP_BATTERY_ENABLE) && defined(IS_BES_BATTERY_MANAGER_ENABLED)
uint8_t ntt_hfp_get_app_battery_percent(void);
#endif

/*
 * Battery 0x31 proactive-notify bridges.
 *
 * Call app_battery_notify_peer_percent_changed() after the Master has saved
 * a new TWS peer battery percentage. Call
 * app_battery_notify_tws_slave_disconnected() from the TWS Slave disconnect
 * callback. Both functions only send the BLE notification from the current
 * TWS Master.
 */
void app_battery_notify_peer_percent_changed(void);
void app_battery_notify_tws_slave_disconnected(void);
#if defined(BESUI_TWS_EN)
void app_battery_clear_index(void);
#endif
#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
void besui_bat_timer_restart(void);
#endif


#ifdef __cplusplus
}
#endif


#endif
