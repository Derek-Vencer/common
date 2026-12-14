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
#include "cmsis_os.h"
#include "tgt_hardware.h"
#include "pmu.h"
#include "hal_timer.h"
#include "hal_gpadc.h"
#include "hal_trace.h"
#include "hal_gpio.h"
#include "hal_iomux.h"
#include "hal_chipid.h"
#include "app_thread.h"
#include "app_battery.h"
#include "nvrecord_env.h"
#include "nvrecord_extension.h"
#include "audio_policy.h"
#include "app_bt.h"
#include "apps.h"
#include "app_hfp.h"
#include "bts_tws_if.h"
#include "../../services/ota/bes_ota/inc/ota_control.h"
#include "earbud_ux_api.h"
#include "bts_core_type.h"
#include "app_ui_api.h"
#include "../earbuds/conn/app_ibrt_customif_cmd.h"
#include "../btapp/bt_app/app_keyhandle.h"

#ifdef APP_BATTERY_ENABLE
#include "app_status_ind.h"
#include "bluetooth_bt_api.h"
#include "app_media_player.h"
#ifdef BT_USB_AUDIO_DUAL_MODE
#include "btusb_audio.h"
#endif
#include <stdlib.h>

#ifdef __INTERCONNECTION__
#include "bluetooth_ble_api.h"
#endif

#if defined(BESUI_TWS_EN)
#include "besui_define.h"
#include "twsui_comm.h"
#include "twsui_charge.h"
#include "app_ui_api.h"
#ifdef BESUI_1WIRE_EN
#include "communication_svr.h"
#endif
#endif
#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
#include "besui_common.h"
#endif
#ifdef BESUI_STEREO_EN
#include "stereoui.h"
#endif

#include "app_ble.h"
#include "communication_svr.h"

#if (defined(BTUSB_AUDIO_MODE) || defined(BTUSB_AUDIO_MODE))
extern "C" bool app_usbaudio_mode_on(void);
#endif

#ifdef MORE_THAN_ONE_TYPE_OF_CHARGER
#include CHIP_SPECIFIC_HDR(charger)
#endif

#ifndef APP_BATTERY_GPADC_CH_NUM
#define APP_BATTERY_GPADC_CH_NUM (HAL_GPADC_CHAN_BATTERY)
#endif

#ifndef GPADC_VBAT_VOLT_DIV
#define GPADC_VBAT_VOLT_DIV (4)
#endif

#ifndef APP_BATTERY_ERR_MV
#define APP_BATTERY_ERR_MV (2800)
#endif

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
/* Both precise and APP voltage curves define 0% at 3200mV.
 * Compare physical ADC voltage, not the unsigned/clamped percentage. */
#define NTT_BATTERY_ZERO_PERCENT_MV (3200)
#endif

#ifndef APP_BATTERY_MIN_MV
#define APP_BATTERY_MIN_MV (3656)//3350
#endif

#ifndef APP_BATTERY_MAX_MV
#define APP_BATTERY_MAX_MV (4200)
#endif

#ifndef APP_BATTERY_PD_MV
#define APP_BATTERY_PD_MV   (3100)
#endif

#ifndef APP_BATTERY_CHARGE_TIMEOUT_MIN
#define APP_BATTERY_CHARGE_TIMEOUT_MIN (90)
#endif

#ifndef APP_BATTERY_CHARGE_OFFSET_MV
#define APP_BATTERY_CHARGE_OFFSET_MV (20)
#endif

#ifndef CHARGER_PLUGINOUT_RESET
#define CHARGER_PLUGINOUT_RESET (1)
#endif

#ifndef CHARGER_PLUGINOUT_DEBOUNCE_MS
#define CHARGER_PLUGINOUT_DEBOUNCE_MS (200)//50
#endif

#ifndef CHARGER_PLUGINOUT_DEBOUNCE_CNT
#define CHARGER_PLUGINOUT_DEBOUNCE_CNT (3)
#endif

#ifdef BESUI_TWS_EN
#undef CHARGER_PLUGINOUT_DEBOUNCE_CNT
#define CHARGER_PLUGINOUT_DEBOUNCE_CNT (10)
#endif

#define APP_BATTERY_CHARGING_PLUGOUT_DEDOUNCE_CNT (APP_BATTERY_CHARGING_PERIODIC_MS<500?3:1)

#define APP_BATTERY_CHARGING_EXTPIN_MEASURE_CNT (APP_BATTERY_CHARGING_PERIODIC_MS<2*1000?2*1000/APP_BATTERY_CHARGING_PERIODIC_MS:1)
#define APP_BATTERY_CHARGING_EXTPIN_DEDOUNCE_CNT (6)

#define APP_BATTERY_CHARGING_OVERVOLT_MEASURE_CNT (APP_BATTERY_CHARGING_PERIODIC_MS<2*1000?2*1000/APP_BATTERY_CHARGING_PERIODIC_MS:1)
#define APP_BATTERY_CHARGING_OVERVOLT_DEDOUNCE_CNT (3)

#define APP_BATTERY_CHARGING_SLOPE_MEASURE_CNT (APP_BATTERY_CHARGING_PERIODIC_MS<20*1000?20*1000/APP_BATTERY_CHARGING_PERIODIC_MS:1)
#define APP_BATTERY_CHARGING_SLOPE_TABLE_COUNT (6)


#define APP_BATTERY_REPORT_INTERVAL (5)

#define APP_BATTERY_MV_BASE ((APP_BATTERY_MAX_MV-APP_BATTERY_PD_MV)/(APP_BATTERY_LEVEL_NUM))

#define APP_BATTERY_STABLE_COUNT (5)
#define APP_BATTERY_MEASURE_PERIODIC_FAST_MS (200)
#ifdef BLE_ONLY_ENABLED
#define APP_BATTERY_MEASURE_PERIODIC_NORMAL_MS (25000)
#else
#define APP_BATTERY_MEASURE_PERIODIC_NORMAL_MS (10*1000) // 10sec
#endif
#define APP_BATTERY_CHARGING_PERIODIC_MS (APP_BATTERY_MEASURE_PERIODIC_NORMAL_MS)

#ifndef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
#define LOW_BAT_VOICE_INTERVAL_COUNT    (30) //5min

static uint16_t g_low_bat_voice_count = 0;
static bool g_low_bat_voice_first = true;
#endif

#define APP_BATTERY_SET_MESSAGE(appevt, status, volt) (appevt = (((uint32_t)status&0xffff)<<16)|(volt&0xffff))
#define APP_BATTERY_GET_STATUS(appevt, status) (status = (appevt>>16)&0xffff)
#define APP_BATTERY_GET_VOLT(appevt, volt) (volt = appevt&0xffff)
#define APP_BATTERY_GET_PRAMS(appevt, prams) ((prams) = appevt&0xffff)
#if defined(IBRT)
extern void app_ibrt_customif_cmd_sync_battery_level(uint8_t current_level);
extern "C" uint8_t icp1205_get_chrg_sts2(void);
/*
 * Implemented by the Sparrow BLE service. It sends the three-byte battery
 * payload through the proactive 0x31 Notify packet.
 */
extern void sparrow_push_battery_level_notify(bool slave_disconnected);
#endif
enum APP_BATTERY_MEASURE_PERIODIC_T
{
    APP_BATTERY_MEASURE_PERIODIC_FAST = 0,
    APP_BATTERY_MEASURE_PERIODIC_NORMAL,
    APP_BATTERY_MEASURE_PERIODIC_CHARGING,

    APP_BATTERY_MEASURE_PERIODIC_QTY,
};

struct APP_BATTERY_MEASURE_CHARGER_STATUS_T
{
    HAL_GPADC_MV_T prevolt;
    int32_t slope_1000[APP_BATTERY_CHARGING_SLOPE_TABLE_COUNT];
    int slope_1000_index;
    int cnt;
};

typedef void (*APP_BATTERY_EVENT_CB_T)(enum APP_BATTERY_STATUS_T, APP_BATTERY_MV_T volt);

struct APP_BATTERY_MEASURE_T
{
    uint32_t start_time;
    enum APP_BATTERY_STATUS_T status;
#ifdef __INTERCONNECTION__
    uint8_t currentBatteryInfo;
    uint8_t lastBatteryInfo;
    uint8_t isMobileSupportSelfDefinedCommand;
#else
    uint8_t currlevel;
#endif
    APP_BATTERY_MV_T currvolt;
    APP_BATTERY_MV_T lowvolt;
    APP_BATTERY_MV_T highvolt;
    APP_BATTERY_MV_T pdvolt;
    uint32_t chargetimeout;
    enum APP_BATTERY_MEASURE_PERIODIC_T periodic;
    HAL_GPADC_MV_T voltage[APP_BATTERY_STABLE_COUNT];
    uint16_t index;
    struct APP_BATTERY_MEASURE_CHARGER_STATUS_T charger_status;
    APP_BATTERY_EVENT_CB_T cb;
    APP_BATTERY_CB_T user_cb;
};

static enum APP_BATTERY_CHARGER_T g_ntt_last_case_state = APP_BATTERY_CHARGER_QTY;

#ifdef IS_BES_BATTERY_MANAGER_ENABLED

static enum APP_BATTERY_CHARGER_T app_battery_charger_forcegetstatus(void);

static void app_battery_pluginout_debounce_start(void);
static void app_battery_pluginout_debounce_handler(void const *param);
osTimerDef (APP_BATTERY_PLUGINOUT_DEBOUNCE, app_battery_pluginout_debounce_handler);
static osTimerId app_battery_pluginout_debounce_timer = NULL;
static uint32_t app_battery_pluginout_debounce_ctx = 0;
static uint32_t app_battery_pluginout_debounce_cnt = 0;
#ifdef IBRT
extern "C" void ntt_case_close_role_switch_reset(void);
extern "C" bool ntt_case_close_role_switch_can_shutdown(void);
static uint8_t aiWangReportNormalLevelHandler(uint16_t current_voltage);
static volatile bool g_ntt_case_shutdown_started = false;
/*
 * Battery measurement valid flag.
 * False means currvolt/currlevel still contain boot default values.
 */
static bool g_battery_measure_valid = false;

/*
 * Last valid battery percentage.
 * Used to prevent boot default 4200mV from being reported as 100%.
 */
static uint8_t g_battery_last_valid_percent = 0xFF;
/*
 * True means OPEN_CASE has canceled the current case-close transaction.
 */
static bool g_ntt_case_open_cancel = false;

extern void wired_uart_get_battery_level(void);

#endif
#ifdef IBRT
extern "C" void ntt_case_state_sync_local_update(
    bool in_case);
#endif
#ifndef MORE_THAN_ONE_TYPE_OF_CHARGER
const
#endif
static enum HAL_GPADC_CHAN_T app_vbat_ch = APP_BATTERY_GPADC_CH_NUM;

#ifndef MORE_THAN_ONE_TYPE_OF_CHARGER
const
#endif
static uint8_t app_vbat_volt_div = GPADC_VBAT_VOLT_DIV;

static void app_battery_timer_handler(void const *param);
osTimerDef (APP_BATTERY, app_battery_timer_handler);
static osTimerId app_battery_timer = NULL;
static struct APP_BATTERY_MEASURE_T app_battery_measure;

//fixed wrong close the earBuds,when charger open
static void earBudsCloseOff_PogonIn_handler(void const *param);
osTimerDef (POGONIN_CLOSE_TIMER, earBudsCloseOff_PogonIn_handler);
static osTimerId pogonPinCloseTimer = NULL;
extern bool  aiWangIsNeedOpenEarBuds(void);

#ifdef IBRT
extern "C" bool ntt_case_close_try_role_switch_before_shutdown(void);
#endif
void earBudsCloseOff_PogonIn_StartTimer(void);
void earBudsCloseOff_PogonIn_StopTimer(void);
extern bool ntt_charging_pwron_pending_shutdown;
extern "C" void wired_uart_mobile_connected_get_box_battery(void);

#include "../btapp/app_rssi/app_rssi.h"
#define NTT_FAST_REMOVE_OBSERVE_MS 3000
#define NTT_FAST_REMOVE_MAX_WAIT_MS 5000
#define NTT_FAST_REMOVE_SAMPLE_MS 200
#define NTT_FAST_REMOVE_SAMPLE_COUNT 5
#define NTT_FAST_REMOVE_WEAK_DBM (-42) /* Factory fallback, never overwritten */
#define NTT_FAST_REMOVE_DROP_DB 8
static bool s_fast_remove_boot_session = false;
static bool s_fast_remove_active = false;
static uint32_t s_fast_remove_start = 0;
static uint32_t s_fast_remove_last = 0;
static int32_t s_fast_remove_sum = 0;
static int8_t s_fast_remove_first = 0;
static uint8_t s_fast_remove_count = 0;
void ntt_case_fast_remove_arm_boot(void)
{
    if (!pmu_ntt_case_closed_latch_get()) return;
    s_fast_remove_boot_session = true;
    s_fast_remove_active = true;
    s_fast_remove_start = hal_sys_timer_get();
    s_fast_remove_last = 0;
    s_fast_remove_sum = 0;
    s_fast_remove_count = 0;
    BATTERY_TRACE(0, "[NTT_FAST_REMOVE] ARM 3000/5000");
}
#define POGONIN_CLOSE_CHECK_INTERVAL_MS          (3000)
#define NTT_BOTH_IN_CASE_FAST_SHUTDOWN_MS         (300)
#define POGONIN_ROLE_SWITCH_WAIT_MAX_COUNT       (10)

#ifdef IBRT
static bool g_pogonin_role_switch_requested = false;
static uint8_t g_pogonin_role_switch_wait_count = 0;
#endif

#define LOW_BAT_ROLE_SWITCH_PENDING_TIMEOUT_COUNT    (180)

/*
 * Normal ADC interval is 10 seconds; 3 calls = 30 seconds.
 */
#define LOW_BAT_ROLE_BATTERY_CHECK_COUNT             (3)

static bool g_low_bat_role_switch_pending = false;
static uint8_t g_low_bat_role_switch_pending_count = 0;
static uint8_t g_low_bat_role_battery_check_count = 0;

/* HFP balancing uses the existing 3-sample battery check cadence (30s
 * in the normal 10s ADC mode). Keep the idle battery policy unchanged. */
#define NTT_HFP_BAT_ROLE_START_PERCENT     (75)
#define NTT_HFP_BAT_ROLE_DIFF_PERCENT      (10)
#define NTT_HFP_BAT_ROLE_PENDING_MS        (60000)
static bool g_low_bat_role_switch_pending_hfp = false;
static uint32_t g_low_bat_role_switch_pending_since = 0;

static void ntt_battery_role_pending_clear(void)
{
    g_low_bat_role_switch_pending = false;
    g_low_bat_role_switch_pending_count = 0;
    g_low_bat_role_switch_pending_hfp = false;
    g_low_bat_role_switch_pending_since = 0;
}

#define NTT_LOW_BAT_POWEROFF_DELAY_MS    (4000)

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
/* Called in main-thread context, never from the ADC interrupt.
 * The retained latch and one-shot protection interlock are already set.
 * Preserve the legacy 4s grace period BEFORE app_deinit disconnects BT.
 * app_deinit still plays the local POWER_OFF prompt and waits for it;
 * do not queue a second prompt here. */
extern "C" void ntt_low_voltage_shutdown_wait(bool app_ready)
{
    if (app_battery_timer != NULL)
        osTimerStop(app_battery_timer);

#ifdef IBRT
    if (app_ready && bts_tws_if_is_tws_link_connected() &&
        app_ibrt_if_get_ui_role() == TWS_UI_MASTER)
    {
        bool requested = app_ui_user_role_switch(false);
        BATTERY_TRACE(1, "[NTT_PROTECT] LOW_VOLTAGE MASTER->SLAVE requested=%d", requested);
    }
    else
    {
        BATTERY_TRACE(0, "[NTT_PROTECT] LOW_VOLTAGE skip role request: not ready/master/TWS");
    }
#endif

    BATTERY_TRACE(1, "[NTT_PROTECT] LOW_VOLTAGE grace start ms=%d",
                  NTT_LOW_BAT_POWEROFF_DELAY_MS);
    osDelay(NTT_LOW_BAT_POWEROFF_DELAY_MS);

#ifdef IBRT
    if (app_ready)
    {
        BATTERY_TRACE(2, "[NTT_PROTECT] LOW_VOLTAGE grace done role=%d tws=%d",
                      app_ibrt_if_get_ui_role(), bts_tws_if_is_tws_link_connected());
    }
    else
#endif
    {
        BATTERY_TRACE(0, "[NTT_PROTECT] LOW_VOLTAGE grace done");
    }
    /* Main now runs normal BT/audio deinit and POWER_OFF prompt. */
}
#else

static osTimerId ntt_low_bat_poweroff_timer = NULL;

static void ntt_low_bat_poweroff_timer_handler(void const *argument)
{
    BATTERY_TRACE(0,"[NTT_LOW_BAT] prompt delay done -> shutdown");

#if defined(BESUI_TWS_EN)
    app_ui_shutdown();
#else
    app_shutdown();
#endif
}

#endif

static volatile bool g_ntt_case_fast_prompt_enabled = false;

extern "C" bool ntt_case_fast_prompt_is_enabled(void)
{
    return g_ntt_case_fast_prompt_enabled;
}

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
#else
osTimerDef(NTT_LOW_BAT_POWEROFF_TIMER,ntt_low_bat_poweroff_timer_handler);
#endif

/*
 * NTT Battery Role Switch Protection
 *
 * The legacy idle policy blocks HFP setup / call / SCO and OTA.
 * The established HFP call has its own explicitly gated battery policy.
 */

static bool ntt_battery_role_switch_hfp_busy(void)
{
    for (uint8_t device_id = 0;device_id < BT_DEVICE_NUM;device_id++)
    {
        struct BT_DEVICE_T *device = app_bt_get_device(device_id);
        if (device == NULL)
        {
            continue;
        }

        if ((device->hfchan_callSetup != BT_HF_CALLSETUP_NONE) ||
            (device->hfchan_call != BT_HFP_CALL_NONE) ||
            (device->hf_audio_state != BT_HFP_AUDIO_DISCON))
        {
            BATTERY_TRACE(4,"[LOW_BAT_ROLE] HFP busy dev=%d setup=%d call=%d audio=%d",
                device_id,
                device->hfchan_callSetup,
                device->hfchan_call,
                device->hf_audio_state);

            return true;
        }
    }

    return false;
}


/* Only an established call with SCO audio may use the HFP exception.
 * A call setup on either mobile slot still blocks the automatic switch. */
static bool ntt_battery_role_switch_hfp_active(void)
{
    bool active = false;
    for (uint8_t device_id = 0; device_id < BT_DEVICE_NUM; device_id++)
    {
        struct BT_DEVICE_T *device = app_bt_get_device(device_id);
        if (device == NULL)
            continue;

        if (device->hfchan_callSetup != BT_HF_CALLSETUP_NONE)
            return false;

        if (device->hfchan_call == BT_HFP_CALL_ACTIVE &&
            device->hf_audio_state == BT_HFP_AUDIO_CON)
            active = true;
    }
    return active;
}

static bool ntt_battery_role_switch_a2dp_streaming(void)
{
    // Check both mobile slots for multipoint streaming.
    for (uint8_t device_id = 0; device_id < BT_DEVICE_NUM; device_id++)
    {
        if (app_bt_is_a2dp_streaming(device_id))
        {
            return true;
        }
    }
    return false;
}

static bool ntt_battery_role_switch_is_blocked(void)
{
    // Defer battery-driven role switch until all A2DP streams pause/stop.
    if (ntt_battery_role_switch_a2dp_streaming())
    {
        BATTERY_TRACE(0, "[LOW_BAT_ROLE] BLOCK: A2DP streaming");
        return true;
    }

    /*
     * OTA firmware upgrade protection
     */
    if (ota_is_in_progress())
    {
        BATTERY_TRACE(0,"[LOW_BAT_ROLE] BLOCK: OTA in progress");
        return true;
    }

    /*
     * HFP call protection
     */
    if (ntt_battery_role_switch_hfp_busy())
    {
        BATTERY_TRACE(0,"[LOW_BAT_ROLE] BLOCK: HFP active");
        return true;
    }

    return false;
}

static void ntt_low_battery_role_switch_check(uint8_t app_percent)
{
    uint8_t local_percent = 0xFF;
    uint8_t peer_percent = 0xFF;
    bool hfp_active = ntt_battery_role_switch_hfp_active();

    /* Keep the existing idle entry threshold; also run the HFP policy
     * above 75% so a new Master can continue an armed balance session. */
    if (!hfp_active && app_percent > 75 && !g_low_bat_role_switch_pending)
    {
        g_low_bat_role_battery_check_count = 0;
        return;
    }

    if (!ntt_case_state_are_both_out())
    {
        ntt_battery_role_pending_clear();
        g_low_bat_role_battery_check_count = 0;
        BATTERY_TRACE(0, "[LOW_BAT_ROLE][TEST24D] BLOCK CASE local=%d peer=%d",
                      ntt_case_state_get_local(), ntt_case_state_get_peer());
        return;
    }

    TWS_UI_ROLE_E current_role = app_ibrt_if_get_ui_role();
    if (current_role != TWS_UI_MASTER)
    {
        if (g_low_bat_role_switch_pending)
            BATTERY_TRACE(0, "[LOW_BAT_ROLE] switch complete, local is SLAVE");

        ntt_battery_role_pending_clear();
        g_low_bat_role_battery_check_count = 0;
        return;
    }

    if (!bts_tws_if_is_tws_link_connected())
    {
        ntt_battery_role_pending_clear();
        g_low_bat_role_battery_check_count = 0;
        BATTERY_TRACE(0, "[LOW_BAT_ROLE] TWS disconnected, skip");
        return;
    }

    /* A single pending guard is shared by idle and HFP requests.
     * HFP retry uses a real-time timeout, including a previous idle
     * request that is still pending when an active call begins. */
    if (g_low_bat_role_switch_pending)
    {
        if (g_low_bat_role_switch_pending_hfp || hfp_active)
        {
            if ((uint32_t)(hal_sys_timer_get() - g_low_bat_role_switch_pending_since) <
                MS_TO_TICKS(NTT_HFP_BAT_ROLE_PENDING_MS))
            {
                BATTERY_TRACE(0, "[HFP_BAT_ROLE] switch pending");
                return;
            }
            BATTERY_TRACE(0, "[HFP_BAT_ROLE] pending timeout, retry allowed");
        }
        else
        {
            g_low_bat_role_switch_pending_count++;
            BATTERY_TRACE(1, "[LOW_BAT_ROLE] switch pending cnt=%d",
                          g_low_bat_role_switch_pending_count);
            if (g_low_bat_role_switch_pending_count < LOW_BAT_ROLE_SWITCH_PENDING_TIMEOUT_COUNT)
                return;
            BATTERY_TRACE(0, "[LOW_BAT_ROLE] switch pending timeout, retry allowed");
        }
        ntt_battery_role_pending_clear();
    }

    if (!hfp_active && app_percent > 75)
    {
        g_low_bat_role_battery_check_count = 0;
        return;
    }

    /* Three valid ADC events; approximately 30s in normal mode. */
    if (++g_low_bat_role_battery_check_count < LOW_BAT_ROLE_BATTERY_CHECK_COUNT)
        return;

    g_low_bat_role_battery_check_count = 0;
    local_percent = hfp_active ? app_percent : app_battery_get_percent();
    peer_percent = app_ibrt_customif_get_tws_peer_battery_level();

    if (local_percent > 100 || peer_percent > 100)
    {
        BATTERY_TRACE(2, "[LOW_BAT_ROLE] invalid local=%u peer=%u", local_percent, peer_percent);
        return;
    }

    bool hfp_was_armed = false;
    if (hfp_active)
    {
        /* The APP cache is used only as a link-freshness indicator.
         * Compare raw 0..100% on both sides, not filtered APP values. */
        if (ntt_app_battery_peer_get() > 100)
        {
            BATTERY_TRACE(0, "[HFP_BAT_ROLE] BLOCK: peer battery not ready");
            return;
        }

        hfp_was_armed = ntt_hfp_battery_role_is_armed();
        int16_t diff = (int16_t)peer_percent - (int16_t)local_percent;
        BATTERY_TRACE(4, "[HFP_BAT_ROLE] CHECK master=%u slave=%u diff=%d armed=%d",
                      local_percent, peer_percent, diff, hfp_was_armed);

        /* The first request requires Master <75% and a 10-point gap.
         * After that the balance session follows the UI role. */
        if ((!hfp_was_armed && local_percent >= NTT_HFP_BAT_ROLE_START_PERCENT) ||
            diff < NTT_HFP_BAT_ROLE_DIFF_PERCENT)
            return;

        if (ntt_battery_role_switch_a2dp_streaming() ||
            ota_is_in_progress() || ntt_rssi_role_switch_is_ota_locked() ||
            !ntt_battery_role_switch_hfp_active())
        {
            BATTERY_TRACE(0, "[HFP_BAT_ROLE] BLOCK: A2DP/OTA/call transition");
            return;
        }
    }
    else
    {
        /* Preserve the original idle comparison (including equality)
         * and the original HFP/A2DP/OTA protection. */
        BATTERY_TRACE(2, "[LOW_BAT_ROLE] local=%d%% peer=%d%%", local_percent, peer_percent);
        if (peer_percent < local_percent)
        {
            BATTERY_TRACE(2, "[LOW_BAT_ROLE] peer battery lower %d < %d", peer_percent, local_percent);
            return;
        }
        if (ntt_battery_role_switch_is_blocked())
        {
            BATTERY_TRACE(0, "[LOW_BAT_ROLE] Role switch deferred: HFP/OTA busy");
            return;
        }
    }

    /* Revalidate links, role and case immediately before requesting. */
    if (!ntt_case_state_are_both_out() ||
        !bts_tws_if_is_tws_link_connected() ||
        app_ibrt_if_get_ui_role() != TWS_UI_MASTER)
    {
        BATTERY_TRACE(0, "[LOW_BAT_ROLE] BLOCK before request: case/link/role");
        return;
    }

    if (hfp_active)
    {
        if (ota_is_in_progress() || ntt_rssi_role_switch_is_ota_locked() ||
            ntt_battery_role_switch_a2dp_streaming() ||
            !ntt_battery_role_switch_hfp_active() || ntt_app_battery_peer_get() > 100)
            return;

        /* Set the latch before the asynchronous request, so the old
         * Master can transfer it in the existing post-swap battery sync.
         * Roll it back if the SDK rejects this first request. */
        ntt_hfp_battery_role_set_armed(true);
        g_low_bat_role_switch_pending_hfp = true;
        BATTERY_TRACE(2, "[HFP_BAT_ROLE] REQUEST MASTER->SLAVE master=%u slave=%u",
                      local_percent, peer_percent);
    }
    else
    {
        if (ntt_battery_role_switch_is_blocked())
            return;
        BATTERY_TRACE(0, "[LOW_BAT_ROLE] peer higher -> role switch");
    }

    g_low_bat_role_switch_pending = true;
    g_low_bat_role_switch_pending_count = 0;
    g_low_bat_role_switch_pending_since = hal_sys_timer_get();
    if (!app_ui_user_role_switch(false))
    {
        if (hfp_active && !hfp_was_armed)
            ntt_hfp_battery_role_set_armed(false);
        ntt_battery_role_pending_clear();
        BATTERY_TRACE(1, "[LOW_BAT_ROLE] request rejected hfp=%d", hfp_active);
    }
}

#define NTT_CHARGER_READY_CHECK_MS    100
#define NTT_CHARGER_READY_COUNT       2

static uint8_t g_ntt_charger_ready_count = 0;

static void ntt_charger_ready_reset(void)
{
    g_ntt_charger_ready_count = 0;
}

static bool ntt_charger_ready_check(void)
{
    bool pmu_ready = (pmu_charger_get_status() == PMU_CHARGER_PLUGIN);

    if (pmu_ready)
    {
        if (g_ntt_charger_ready_count < NTT_CHARGER_READY_COUNT)
        {
            g_ntt_charger_ready_count++;
        }
    }
    else
    {
        g_ntt_charger_ready_count = 0;
    }

    BATTERY_TRACE(3,"[NTT_CHARGER_READY] pmu=%d app=%d cnt=%d",pmu_ready,app_battery_is_charging(),g_ntt_charger_ready_count);
    return (g_ntt_charger_ready_count >= NTT_CHARGER_READY_COUNT);
}

static bool ntt_case_shutdown_charger_gate(void)
{
    if (!ntt_charging_pwron_pending_shutdown ||
        g_ntt_case_open_cancel)
    {
        ntt_charger_ready_reset();
        return false;
    }

    if (pmu_ntt_case_closed_latch_get())
    {
        BATTERY_TRACE(0,
            "[NTT_POWER_OFF] CASE_CLOSED latch=1 "
            "-> bypass PMU charger gate");

        BATTERY_TRACE(2, "[NTT_CASE_RSSI_DIAG] SHUTDOWN_GATE latch=1 tws=%d", bts_tws_if_is_tws_link_connected());
        ntt_charger_ready_reset();

        return true;
    }

    if (!ntt_charger_ready_check())
    {
        BATTERY_TRACE(0,
            "[NTT_POWER_OFF] waiting PMU charger");

        if (pogonPinCloseTimer != NULL)
        {
            osTimerStop(pogonPinCloseTimer);

            osStatus status = osTimerStart(
                pogonPinCloseTimer,
                NTT_CHARGER_READY_CHECK_MS);

            if (status != osOK)
            {
                BATTERY_TRACE(1,
                    "[NTT_POWER_OFF] ERROR restart timer status=%d",
                    status);
            }
        }
        else
        {
            BATTERY_TRACE(0,
                "[NTT_POWER_OFF] ERROR timer=NULL");
        }

        return false;
    }

    BATTERY_TRACE(0,
        "[NTT_POWER_OFF] charger ready confirmed");

    return true;
}

void ntt_case_poweroff_cancel(void)
{
    ntt_charger_ready_reset();
    /*
     * Mark the current case-close transaction as canceled.
     */
    g_ntt_case_open_cancel = true;

    /*
     * Invalidate pending shutdown request first.
     */
    ntt_charging_pwron_pending_shutdown = false;

    /*
     * Stop pending Pogo-In shutdown timer.
     */
    earBudsCloseOff_PogonIn_StopTimer();

#ifdef IBRT
    /*
     * Cancel pending role-switch state.
     */
    g_pogonin_role_switch_requested = false;
    g_pogonin_role_switch_wait_count = 0;
    ntt_case_close_role_switch_reset();
#endif

    BATTERY_TRACE(0,"[POWER_OFF] canceled by OPEN_CASE");
}

void ntt_case_poweroff_enable(void)
{
    if (!ntt_charging_pwron_pending_shutdown)
    {
        ntt_charger_ready_reset();

        BATTERY_TRACE(0,"[POWER_OFF] new shutdown transaction");
    }

    g_ntt_case_open_cancel = false;
    ntt_charging_pwron_pending_shutdown = true;

    BATTERY_TRACE(0,"[POWER_OFF] enabled by POWER_OFF");
}

extern "C" void ntt_fast_remove_mobile_reconnect_request(void);
extern "C" void ntt_fast_remove_case_out_update(void);

/*
 * Per-ear RSSI calibration in NV. The application may overwrite or clear
 * either measurement; the next automatic sample replaces that field.
 */
#define NTT_RSSI_CAL_MAGIC 0xA6
#define NTT_RSSI_THRESHOLD_MAGIC 0x5D
#define NTT_RSSI_CAL_CASE  0x01
#define NTT_RSSI_CAL_OUT   0x02

extern "C" bool ntt_rssi_calibration_read(uint8_t *valid, int8_t *in_case,
                                           int8_t *removed)
{
    if (!valid || !in_case || !removed) return false;
    NV_EXTENSION_RECORD_T *nv = nv_record_get_extension_entry_ptr();
    if (!nv) return false;
    const NTT_RSSI_CAL_NV_T *cal = &nv->sdk_reserve.info.ntt_rssi_cal;
    uint8_t flags = (cal->magic == NTT_RSSI_CAL_MAGIC) ? (cal->valid & 0x03) : 0;
    *valid = flags;
    *in_case = (flags & NTT_RSSI_CAL_CASE) ? cal->case_dbm : 0;
    *removed = (flags & NTT_RSSI_CAL_OUT) ? cal->remove_dbm : 0;
    return true;
}

extern "C" bool ntt_rssi_calibration_write(uint8_t mask, uint8_t valid,
                                            int8_t in_case, int8_t removed)
{
    if ((mask & ~0x03) || !mask || (valid & ~0x03)) return false;
    if (((mask & valid & NTT_RSSI_CAL_CASE) && (in_case > -1 || in_case < -110)) ||
        ((mask & valid & NTT_RSSI_CAL_OUT) && (removed > -1 || removed < -110)))
        return false;

    NV_EXTENSION_RECORD_T *nv = nv_record_get_extension_entry_ptr();
    if (!nv) return false;

    uint32_t lock = nv_record_pre_write_operation();
    NTT_RSSI_CAL_NV_T *cal = &nv->sdk_reserve.info.ntt_rssi_cal;
    if (cal->magic != NTT_RSSI_CAL_MAGIC) {
        cal->valid = 0;
        cal->case_dbm = 0;
        cal->remove_dbm = 0;
    }
    cal->magic = NTT_RSSI_CAL_MAGIC;
    cal->valid = (cal->valid & ~mask) | (valid & mask);
    if (mask & NTT_RSSI_CAL_CASE) cal->case_dbm = in_case;
    if (mask & NTT_RSSI_CAL_OUT) cal->remove_dbm = removed;
    uint8_t saved_valid = cal->valid;
    nv_record_extension_update();
    nv_record_post_write_operation(lock);
    nv_record_flash_flush();
    BATTERY_TRACE(4, "[NTT_RSSI_CAL] WRITE mask=%d valid=%d case=%d out=%d",
                  mask, saved_valid, in_case, removed);
    return true;
}

/* Threshold override is independent of measured RSSI averages. */
extern "C" bool ntt_rssi_threshold_read(int8_t *effective, int8_t *factory,
                                         uint8_t *overridden)
{
    if (!effective || !factory || !overridden) return false;
    NV_EXTENSION_RECORD_T *nv = nv_record_get_extension_entry_ptr();
    if (!nv) return false;
    const NTT_RSSI_CAL_NV_T *cal = &nv->sdk_reserve.info.ntt_rssi_cal;
    *factory = NTT_FAST_REMOVE_WEAK_DBM;
    *overridden = (cal->threshold_magic == NTT_RSSI_THRESHOLD_MAGIC &&
                   cal->threshold_dbm >= -110 && cal->threshold_dbm <= -1) ? 1 : 0;
    *effective = *overridden ? cal->threshold_dbm : *factory;
    return true;
}

extern "C" bool ntt_rssi_threshold_write(int8_t threshold)
{
    if (threshold < -110 || threshold > -1) return false;
    NV_EXTENSION_RECORD_T *nv = nv_record_get_extension_entry_ptr();
    if (!nv) return false;
    uint32_t lock = nv_record_pre_write_operation();
    NTT_RSSI_CAL_NV_T *cal = &nv->sdk_reserve.info.ntt_rssi_cal;
    cal->threshold_dbm = threshold;
    cal->threshold_magic = NTT_RSSI_THRESHOLD_MAGIC;
    nv_record_extension_update();
    nv_record_post_write_operation(lock);
    nv_record_flash_flush();
    BATTERY_TRACE(1, "[NTT_RSSI_CAL] THRESHOLD SET=%d factory=%d",
                  threshold, NTT_FAST_REMOVE_WEAK_DBM);
    return true;
}

static bool ntt_case_fast_remove_guard(void)
{
    if (!s_fast_remove_active) return false;
    if (!pmu_ntt_case_closed_latch_get() || g_ntt_case_open_cancel) {
        s_fast_remove_active = false;
        return false;
    }
    uint32_t now = hal_sys_timer_get();
    uint32_t elapsed = TICKS_TO_MS(now - s_fast_remove_start);
    if (elapsed >= NTT_FAST_REMOVE_MAX_WAIT_MS) {
        s_fast_remove_active = false;
        BATTERY_TRACE(2, "[NTT_FAST_REMOVE] TIMEOUT ms=%d samples=%d", elapsed, s_fast_remove_count);
        return false;
    }
    if (elapsed >= NTT_FAST_REMOVE_OBSERVE_MS &&
        s_fast_remove_count < NTT_FAST_REMOVE_SAMPLE_COUNT &&
        (s_fast_remove_last == 0 ||
         TICKS_TO_MS(now - s_fast_remove_last) >= NTT_FAST_REMOVE_SAMPLE_MS)) {
        int8_t rssi = 0;
        s_fast_remove_last = now;
        if (ntt_case_fast_remove_read_tws_rssi(&rssi)) {
            if (s_fast_remove_count == 0) s_fast_remove_first = rssi;
            s_fast_remove_sum += rssi;
            s_fast_remove_count++;
            BATTERY_TRACE(3, "[NTT_FAST_REMOVE] SAMPLE n=%d rssi=%d ms=%d", s_fast_remove_count, rssi, elapsed);
        }
    }
    if (s_fast_remove_count == NTT_FAST_REMOVE_SAMPLE_COUNT) {
        int32_t avg = s_fast_remove_sum / NTT_FAST_REMOVE_SAMPLE_COUNT;
        int8_t threshold = NTT_FAST_REMOVE_WEAK_DBM;
        int8_t factory = NTT_FAST_REMOVE_WEAK_DBM;
        uint8_t overridden = 0;
        ntt_rssi_threshold_read(&threshold, &factory, &overridden);
        bool weak = avg <= threshold;
        BATTERY_TRACE(4, "[NTT_FAST_REMOVE] threshold=%d factory=%d override=%d avg=%d",
                      threshold, factory, overridden, avg);
        /* Save the measured average in this ear only. */
        ntt_rssi_calibration_write(weak ? NTT_RSSI_CAL_OUT : NTT_RSSI_CAL_CASE,
                                   weak ? NTT_RSSI_CAL_OUT : NTT_RSSI_CAL_CASE,
                                   (int8_t)avg, (int8_t)avg);
        s_fast_remove_active = false;
        BATTERY_TRACE(4, "[NTT_FAST_REMOVE] DECISION avg=%d first=%d weak=%d ms=%d", avg, s_fast_remove_first, weak, elapsed);
        if (weak) {
            pmu_ntt_case_closed_latch_set(false);
            ntt_charging_pwron_pending_shutdown = false;
#ifdef IBRT
            g_pogonin_role_switch_requested = false;
            g_pogonin_role_switch_wait_count = 0;
#endif
            BATTERY_TRACE(0, "[NTT_FAST_REMOVE] EXIT latch=0 shutdown canceled");
            ntt_fast_remove_case_out_update();
            ntt_fast_remove_mobile_reconnect_request();
            return true;
        }
        return false;
    }
    if (pogonPinCloseTimer != NULL) {
        osTimerStop(pogonPinCloseTimer);
        osTimerStart(pogonPinCloseTimer, 100);
    }
    BATTERY_TRACE(3, "[NTT_FAST_REMOVE] WAIT ms=%d tws=%d samples=%d", elapsed, bts_tws_if_is_tws_link_connected(), s_fast_remove_count);
    return true;
}

static void earBudsCloseOff_PogonIn_handler(void const *param)
{
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
        return;
#endif
#ifdef IBRT
    bool role_switch_timed_out = false;
#endif
    if (ntt_case_fast_remove_guard()) return;
    int8_t charging = app_battery_is_charging();
    uint8_t case_state = ntt_case_state_get_local();

    enum PMU_CHARGER_STATUS_T pmu_charger = pmu_charger_get_status();
    BATTERY_TRACE(4,"[NTT_CHARGER_TIMING] app=%d pmu=%d case=%d latch=%d",charging,pmu_charger,case_state,pmu_ntt_case_closed_latch_get());

    /*
     * NTT:
     * Persistent Case-Close latch stored in PMU NOT_RESET register.
     *
     * latch = 1:
     *   Charging case has explicitly sent CMD_POWER_OFF.
     *
     * latch = 0:
     *   Case Close has not been confirmed, or CMD_OPEN_CASE
     *   has explicitly cleared it.
     */
    bool case_closed_latched = pmu_ntt_case_closed_latch_get();

    BATTERY_TRACE(5,"[POWER_OFF] PogonIn handler charging=%d pending=%d open_cancel=%d case=%d latch=%d",
        charging,
        ntt_charging_pwron_pending_shutdown,
        g_ntt_case_open_cancel,
        case_state,
        case_closed_latched);

    /*
     * ------------------------------------------------------------
     * Priority 0:
     * Obsolete timer callback.
     * ------------------------------------------------------------
     */
    if (!ntt_charging_pwron_pending_shutdown)
    {
        BATTERY_TRACE(0,"[POWER_OFF] pending=0 -> ignore stale timer callback");
        return;
    }

    /*
     * ------------------------------------------------------------
     * Priority 1:
     * Explicit CMD_OPEN_CASE has the highest priority.
     *
     * ntt_case_poweroff_cancel() sets:
     *     g_ntt_case_open_cancel = true
     *
     * CMD_OPEN_CASE also clears PMU Case-Close latch.
     *
     * Therefore a real OPEN_CASE always cancels shutdown.
     * ------------------------------------------------------------
     */
    if (g_ntt_case_open_cancel)
    {
        BATTERY_TRACE(4,"[POWER_OFF] OPEN_CASE confirmed charging=%d case=%d latch=%d -> cancel shutdown",
            charging,
            case_state,
            case_closed_latched);

        ntt_charging_pwron_pending_shutdown = false;

#ifdef IBRT
        g_pogonin_role_switch_requested = false;
        g_pogonin_role_switch_wait_count = 0;
        ntt_case_close_role_switch_reset();
#endif

        return;
    }

    /*
     * ------------------------------------------------------------
     * Priority 2:
     * CASE_CLOSED retention latch.
     *
     * Once CMD_POWER_OFF has confirmed Case Close:
     *
     *   charging=0
     *   charger PLUGOUT
     *   AC_OUT
     *   Pogo HIGH/LOW bounce
     *   temporary OUT_CASE
     *
     * are NOT allowed to cancel shutdown.
     *
     * Only CMD_OPEN_CASE may clear this latch.
     * ------------------------------------------------------------
     */
    if (case_closed_latched)
    {
        if (!charging)
        {
            BATTERY_TRACE(3,"[POWER_OFF] charging=0 but CASE_CLOSED latch=1 case=%d -> ignore pogo bounce",case_state);
        }

        if (case_state == NTT_CASE_STATE_OUT_CASE)
        {
            BATTERY_TRACE(2,"[POWER_OFF] OUT_CASE detected but CASE_CLOSED latch=1 -> ignore false OUT_CASE");
        }
    }
    else
    {
        /*
         * --------------------------------------------------------
         * No Case-Close latch:
         *
         * In the normal condition charger removal means
         * the earbud should remain powered on.
         * --------------------------------------------------------
         */
        if (!charging)
        {
            BATTERY_TRACE(3,"[POWER_OFF] charging=0 latch=0 case=%d -> cancel shutdown",case_state);
            ntt_charging_pwron_pending_shutdown = false;

#ifdef IBRT
            g_pogonin_role_switch_requested = false;
            g_pogonin_role_switch_wait_count = 0;
            ntt_case_close_role_switch_reset();
#endif

            return;
        }

        /*
         * If there is no Case-Close latch and OUT_CASE
         * has been confirmed, shutdown must also be canceled.
         */
        if (case_state == NTT_CASE_STATE_OUT_CASE)
        {
            BATTERY_TRACE(3,"[POWER_OFF] OUT_CASE confirmed and latch=0 -> cancel shutdown");

            ntt_charging_pwron_pending_shutdown = false;

#ifdef IBRT
            g_pogonin_role_switch_requested = false;
            g_pogonin_role_switch_wait_count = 0;
            ntt_case_close_role_switch_reset();
#endif

            return;
        }
    }

    /*
     * ------------------------------------------------------------
     * At this point:
     *
     * Case A:
     *   latch=1
     *   -> Case Close has been explicitly confirmed.
     *
     * Case B:
     *   latch=0 + charging=1
     *   -> legacy charging shutdown flow is still valid.
     *
     * Continue toward role-switch/shutdown.
     * ------------------------------------------------------------
     */
    if (case_state != NTT_CASE_STATE_IN_CASE)
    {
        BATTERY_TRACE(3,"[POWER_OFF] case=%d not IN_CASE charging=%d latch=%d -> continue shutdown validation",
            case_state,
            charging,
            case_closed_latched);
    }

    BATTERY_TRACE(0,"[POWER_OFF] condition valid -> check role switch");

#ifdef IBRT

    /*
     * ------------------------------------------------------------
     * Role switch already requested.
     * ------------------------------------------------------------
     */
    if (g_pogonin_role_switch_requested)
    {
        /*
         * Re-check OPEN_CASE before every delayed shutdown step.
         */
        if (g_ntt_case_open_cancel)
        {
            BATTERY_TRACE(0,"[POWER_OFF] role switch wait canceled by OPEN_CASE");

            g_pogonin_role_switch_requested = false;
            g_pogonin_role_switch_wait_count = 0;

            ntt_case_close_role_switch_reset();

            ntt_charging_pwron_pending_shutdown = false;

            return;
        }

        /*
         * OUT_CASE cancels only if Case Close is NOT latched.
         */
        if (!pmu_ntt_case_closed_latch_get() && (ntt_case_state_get_local() == NTT_CASE_STATE_OUT_CASE))
        {
            BATTERY_TRACE(0,"[POWER_OFF] role switch wait canceled by OUT_CASE with latch=0");

            g_pogonin_role_switch_requested = false;
            g_pogonin_role_switch_wait_count = 0;
            ntt_case_close_role_switch_reset();
            ntt_charging_pwron_pending_shutdown = false;

            return;
        }

        if (ntt_case_close_role_switch_can_shutdown())
        {
            /*
            * Final protection before shutdown.
            *
            * OPEN_CASE must cancel pending shutdown.
            */
            if (g_ntt_case_open_cancel)
            {
                BATTERY_TRACE(0,"[POWER_OFF] final shutdown canceled by OPEN_CASE");

                g_pogonin_role_switch_requested = false;
                g_pogonin_role_switch_wait_count = 0;

                ntt_case_close_role_switch_reset();

                ntt_charging_pwron_pending_shutdown = false;

                return;
            }

            /*
            * OUT_CASE cancels shutdown only when
            * Case Close latch has been released.
            */
            bool final_latch = pmu_ntt_case_closed_latch_get();

            if (!final_latch && (ntt_case_state_get_local() == NTT_CASE_STATE_OUT_CASE))
            {
                BATTERY_TRACE(0,"[POWER_OFF] final shutdown canceled by OUT_CASE latch=0");

                g_pogonin_role_switch_requested = false;
                g_pogonin_role_switch_wait_count = 0;

                ntt_case_close_role_switch_reset();

                ntt_charging_pwron_pending_shutdown = false;

                return;
            }

            /*
            * Wait until real PMU charger AC_ON is confirmed.
            *
            * AC_ON must be detected twice consecutively,
            * with 100ms between checks.
            *
            * Do not clear pending_shutdown or role-switch
            * state while waiting.
            */
            if (!ntt_case_shutdown_charger_gate())
            {
                return;
            }

            /*
            * Charger is ready.
            * Complete shutdown preparation.
            */
            BATTERY_TRACE(2,"[POWER_OFF] role switch done charger ready latch=%d",final_latch);

            set_pair_status(1);
            wired_uart_get_battery_level();

            g_pogonin_role_switch_requested = false;
            g_pogonin_role_switch_wait_count = 0;

            bool both_in_case =
                (ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE) &&
                (ntt_case_state_get_peer() == NTT_CASE_STATE_IN_CASE);

            g_ntt_case_fast_prompt_enabled = both_in_case && pmu_ntt_case_closed_latch_get() && !ota_is_in_progress();

            /*
            * Shutdown is now committed.
            */
            ntt_charging_pwron_pending_shutdown = false;
            g_ntt_case_shutdown_started = true;

            BATTERY_TRACE(0,"[POWER_OFF] shutdown started -> block timer restore");
            BATTERY_TRACE(2,"[NTT_POWER_OFF_PROMPT] case_close=%d ota=%d",g_ntt_case_fast_prompt_enabled,ota_is_in_progress());
#ifdef IBRT
            if (app_battery_is_charging() == 1)
                ntt_app_battery_local_reset_for_shutdown();
#endif
            app_shutdown();

            return;
        }
        /*
         * Role switch has not completed yet.
         *
         * Keep waiting instead of falling through
         * to the normal shutdown path.
         */
        g_pogonin_role_switch_wait_count++;

        BATTERY_TRACE(1,
            "[POWER_OFF] wait role switch cnt=%d",
            g_pogonin_role_switch_wait_count);

        if (g_pogonin_role_switch_wait_count <
            POGONIN_ROLE_SWITCH_WAIT_MAX_COUNT)
        {
            /*
             * Recheck role switch after 3000ms.
             */
            earBudsCloseOff_PogonIn_StartTimer();

            return;
        }

        /*
         * Role switch timeout.
         *
         * Do not bypass PMU charger-ready protection.
         */
        BATTERY_TRACE(0,
            "[POWER_OFF] role switch timeout cnt=%d",
            g_pogonin_role_switch_wait_count);

        /*
         * Timeout: do not request role switch again in this callback.
         * The common final shutdown gate below checks PMU charger readiness.
         * Keep pending_shutdown true until that gate succeeds.
         */
        role_switch_timed_out = true;
        g_pogonin_role_switch_requested = false;
        g_pogonin_role_switch_wait_count = 0;
        ntt_case_close_role_switch_reset();

        BATTERY_TRACE(0, "[POWER_OFF] role switch timeout -> final charger gate");
    }
    /*
     * ------------------------------------------------------------
     * Before requesting role switch, validate once again.
     * ------------------------------------------------------------
     */
    if (g_ntt_case_open_cancel)
    {
        BATTERY_TRACE(0,"[POWER_OFF] before role switch OPEN_CASE -> cancel");

        ntt_charging_pwron_pending_shutdown = false;
        return;
    }

    bool before_rs_latch = pmu_ntt_case_closed_latch_get();

    if (!before_rs_latch && (ntt_case_state_get_local() == NTT_CASE_STATE_OUT_CASE))
    {
        BATTERY_TRACE(0,"[POWER_OFF] before role switch OUT_CASE latch=0 -> cancel");
        ntt_charging_pwron_pending_shutdown = false;
        return;
    }

    /*
     * Test3: skip role switch ONLY for retained-latch boot where
     * BOTH local and peer explicitly report IN_CASE.
     * Unknown/OUT_CASE states keep the original role-switch guard.
     * Normal case-close and single-ear shutdown are unchanged.
     */
    bool test3_skip_role_switch =
        s_fast_remove_boot_session &&
        before_rs_latch &&
        (ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE) &&
        (ntt_case_state_get_peer() == NTT_CASE_STATE_IN_CASE);

    BATTERY_TRACE(5, "[NTT_TEST3_RS] boot=%d latch=%d local=%d peer=%d skip=%d",
                  s_fast_remove_boot_session, before_rs_latch,
                  ntt_case_state_get_local(), ntt_case_state_get_peer(),
                  test3_skip_role_switch);

    if (!test3_skip_role_switch &&
        !role_switch_timed_out &&
        ntt_case_close_try_role_switch_before_shutdown())
    {
        BATTERY_TRACE(1,"[POWER_OFF] role switch requested latch=%d",before_rs_latch);
        g_pogonin_role_switch_requested = true;
        g_pogonin_role_switch_wait_count = 0;
        earBudsCloseOff_PogonIn_StartTimer();
        return;
    }

#endif

    /*
     * ------------------------------------------------------------
     * Final shutdown guard.
     * ------------------------------------------------------------
     */
    if (g_ntt_case_open_cancel)
    {
        BATTERY_TRACE(0,"[POWER_OFF] final shutdown canceled by OPEN_CASE");
        ntt_charging_pwron_pending_shutdown = false;
        return;
    }

    bool final_latch = pmu_ntt_case_closed_latch_get();

    /*
     * OUT_CASE is only authoritative when there is
     * no retained Case-Close confirmation.
     */
    if (!final_latch && (ntt_case_state_get_local() == NTT_CASE_STATE_OUT_CASE))
    {
        BATTERY_TRACE(0,"[POWER_OFF] final shutdown canceled OUT_CASE latch=0");
        ntt_charging_pwron_pending_shutdown = false;
        return;
    }

    if (!ntt_case_shutdown_charger_gate())
    {
        return;
    }
    BATTERY_TRACE(2,"[POWER_OFF] shutdown now charging=%d case=%d latch=%d",
        app_battery_is_charging(),
        ntt_case_state_get_local(),
        final_latch);

    bool both_in_case =
        (ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE) &&
        (ntt_case_state_get_peer() == NTT_CASE_STATE_IN_CASE);

    g_ntt_case_fast_prompt_enabled =
        both_in_case &&
        pmu_ntt_case_closed_latch_get() &&
        !ota_is_in_progress();

    ntt_charging_pwron_pending_shutdown = false;
    g_ntt_case_shutdown_started = true;

    BATTERY_TRACE(0,"[POWER_OFF] shutdown started -> block timer restore");
    BATTERY_TRACE(2, "[NTT_POWER_OFF_PROMPT] case_close=%d ota=%d",g_ntt_case_fast_prompt_enabled,ota_is_in_progress());
    BATTERY_TRACE(4,"[NTT_SHUTDOWN_DIAG] latch=%d charger=%d pending=%d started=%d",
        pmu_ntt_case_closed_latch_get(),
        pmu_charger_get_status(),
        ntt_charging_pwron_pending_shutdown,
        g_ntt_case_shutdown_started);

#ifdef IBRT
    if (app_battery_is_charging() == 1)
        ntt_app_battery_local_reset_for_shutdown();
#endif
    app_shutdown();
}

void earBudsCloseOff_PogonIn_StartTimer(void)
{
    BATTERY_TRACE(2,"[NTT_TIMER] legacy start pending=%d latch=%d",ntt_charging_pwron_pending_shutdown,pmu_ntt_case_closed_latch_get());
    
    if (NULL == pogonPinCloseTimer)
    {
        pogonPinCloseTimer = osTimerCreate(osTimer(POGONIN_CLOSE_TIMER), osTimerOnce, NULL);
    }

    if (NULL == pogonPinCloseTimer)
    {
        BATTERY_TRACE(0,"[POWER_OFF] create close-case timer failed");
        return;
    }

    osTimerStop(pogonPinCloseTimer);
    osTimerStart(pogonPinCloseTimer, POGONIN_CLOSE_CHECK_INTERVAL_MS);
}

void earBudsCloseOff_PogonIn_StopTimer(void)
{
    if (NULL != pogonPinCloseTimer)
    {
        osTimerStop(pogonPinCloseTimer);
    }
    BATTERY_TRACE(0,"[CASE_OPEN] stop close-case power off timer");
}

void earBudsCloseOff_PowerOff_StartTimer(void)
{
    if (NULL == pogonPinCloseTimer)
    {
        pogonPinCloseTimer = osTimerCreate(osTimer(POGONIN_CLOSE_TIMER),osTimerOnce,NULL);
    }

    osTimerStop(pogonPinCloseTimer);
    osTimerStart(pogonPinCloseTimer, 1600);
    BATTERY_TRACE(0,"[POWER_OFF] start 1.6s charger check timer");
}

extern "C" void ntt_case_poweroff_start_timer(void)
{
    if (NULL == pogonPinCloseTimer)
    {
        pogonPinCloseTimer =
            osTimerCreate(osTimer(POGONIN_CLOSE_TIMER),
                          osTimerOnce,
                          NULL);
    }

    if (NULL == pogonPinCloseTimer)
    {
        BATTERY_TRACE(0,
            "[POWER_OFF] create timer failed");
        return;
    }

    uint32_t delay_ms = POGONIN_CLOSE_CHECK_INTERVAL_MS;

#ifdef IBRT
    if (pmu_ntt_case_closed_latch_get() &&
        ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE &&
        ntt_case_state_get_peer() == NTT_CASE_STATE_IN_CASE)
    {
        delay_ms = NTT_BOTH_IN_CASE_FAST_SHUTDOWN_MS;

        BATTERY_TRACE(0,
            "[POWER_OFF][FAST] both in case -> 300ms shutdown check");
    }
#endif

    osTimerStop(pogonPinCloseTimer);

    osStatus status = osTimerStart(pogonPinCloseTimer, delay_ms);

    BATTERY_TRACE(2,
        "[POWER_OFF] shutdown timer start delay=%d status=%d",
        delay_ms,
        status);
}

//-------------------------------------------------------------------------------------------


extern "C" void aw_ntc_detect_process(uint16_t ad_volt);
static int app_battery_charger_handle_process(void);
static uint8_t aiWangReportNormalLevelHandler(uint16_t current_voltage){
	static const int battery_table_level[11] = {4140,4077,3987,3918,3847,3800,3768,3742,3705,3656}; //unit:mv
	uint8_t level = 0;
	uint8_t index = 0;
	//uint16_t last_mv = battery_table_level[0];
	for (index = 0; index < sizeof(battery_table_level)/sizeof(battery_table_level[0]); index++)
	{
		if(app_battery_measure.currvolt >= battery_table_level[index]) {
			level   = 10 - index;
			//last_mv = battery_table_level[0];
			break;
		}
	}
	return level;
}

/*
 * App 專用精細電量百分比。
 *
 * 依照 SBC Battery Voltage Curve：
 *
 *   0% = 3200mV
 *  10% = 3656mV
 *  20% = 3705mV
 *  30% = 3742mV
 *  40% = 3768mV
 *  50% = 3800mV
 *  60% = 3847mV
 *  70% = 3918mV
 *  80% = 3987mV
 *  90% = 4077mV
 * 100% = 4140mV
 *
 * 各區間內使用線性內插。
 */
uint8_t app_battery_get_precise_percent(void)
{
    uint16_t volt;
    uint8_t percent = 0;

    /*
     * Do not use the boot default voltage before the first
     * valid ADC battery measurement is available.
     */
    if (!g_battery_measure_valid)
    {
        BATTERY_TRACE(2,"[BAT_PRECISE] invalid, boot volt=%d last=%d",app_battery_measure.currvolt,g_battery_last_valid_percent);
        return 0xFF;
    }

    /*
     * Battery voltage is valid after the first ADC measurement.
     */
    volt = app_battery_measure.currvolt;

    /*
     * Battery voltage thresholds in ascending order.
     */
    static const uint16_t voltage_table[] =
    {
        3200,   //   0%
        3656,   //  10%
        3705,   //  20%
        3742,   //  30%
        3768,   //  40%
        3800,   //  50%
        3847,   //  60%
        3918,   //  70%
        3987,   //  80%
        4077,   //  90%
        4140    // 100%
    };

    static const uint8_t percent_table[] =
    {
          0,
         10,
         20,
         30,
         40,
         50,
         60,
         70,
         80,
         90,
        100
    };

    const uint8_t table_count = sizeof(voltage_table) / sizeof(voltage_table[0]);

    /*
     * 3200mV or below = 0%.
     */
    if (volt <= voltage_table[0])
    {
        percent = 0;
    }
    /*
     * 4195mV or above = 100%.
     */
    else if (volt >= voltage_table[table_count - 1])
    {
        percent = 100;
    }
    else
    {
        for (uint8_t i = 0; i < (table_count - 1); i++)
        {
            uint16_t low_volt = voltage_table[i];
            uint16_t high_volt = voltage_table[i + 1];
            if ((volt >= low_volt) && (volt < high_volt))
            {
                uint8_t low_percent = percent_table[i];
                uint8_t high_percent = percent_table[i + 1];
                uint32_t volt_offset = (uint32_t)(volt - low_volt);
                uint32_t volt_range = (uint32_t)(high_volt - low_volt);
                uint32_t percent_range = (uint32_t)(high_percent - low_percent);

                /*
                 * Linear interpolation.
                 */
                percent = low_percent + (uint8_t)((volt_offset * percent_range) / volt_range);
                break;
            }
        }
    }

    /*
     * Save the latest valid percentage.
     */
    g_battery_last_valid_percent = percent;
    BATTERY_TRACE(2,"[BAT_PRECISE] volt=%d percent=%d",volt,percent);
    return percent;
}

/*
 * Common rounded battery curve. Only the APP display path uses the
 * calibrated full-voltage endpoint; raw TWS, role policy and case
 * protocol keep their previous conversion.
 */
static uint8_t app_battery_get_rounded_percent(uint16_t volt, uint16_t full_mv)
{
    const uint16_t battery_voltage_table[] =
    {
        3200, /*   0% */
        3656, /*  10% */
        3705, /*  20% */
        3742, /*  30% */
        3768, /*  40% */
        3800, /*  50% */
        3847, /*  60% */
        3918, /*  70% */
        3987, /*  80% */
        4077, /*  90% */
        full_mv, /* 100% */
    };

    static const uint8_t battery_percent_table[] =
    {
          0,
         10,
         20,
         30,
         40,
         50,
         60,
         70,
         80,
         90,
        100,
    };

    const uint8_t table_count = sizeof(battery_voltage_table) / sizeof(battery_voltage_table[0]);
    uint8_t percent = 0;
    uint8_t index;

    /*
     * Battery discharge curve:
     *
     * full_mv = 100% (4140 policy / 4100 APP)
     * 4077mV =  90%
     * 3987mV =  80%
     * 3918mV =  70%
     * 3847mV =  60%
     * 3800mV =  50%
     * 3768mV =  40%
     * 3742mV =  30%
     * 3705mV =  20%
     * 3656mV =  10%
     * 3200mV =   0%
     */

    if (volt <= battery_voltage_table[0])
    {
        percent = 0;
    }
    else if (volt >= battery_voltage_table[table_count - 1])
    {
        percent = 100;
    }
    else
    {
        for (index = 1; index < table_count; index++)
        {
            if (volt <= battery_voltage_table[index])
            {
                uint16_t volt_low;
                uint16_t volt_high;
                uint16_t volt_range;
                uint16_t volt_offset;

                uint8_t percent_low;
                uint8_t percent_high;
                uint8_t percent_range;

                volt_low = battery_voltage_table[index - 1];
                volt_high = battery_voltage_table[index];
                percent_low = battery_percent_table[index - 1];
                percent_high = battery_percent_table[index];
                volt_range = volt_high - volt_low;
                volt_offset = volt - volt_low;
                percent_range = percent_high - percent_low;

                /*
                 * Perform piecewise linear interpolation.
                 * Add half of the divisor for nearest rounding.
                 */
                percent = percent_low + (uint8_t)(((uint32_t)volt_offset * percent_range + (volt_range / 2)) / volt_range);

                break;
            }
        }
    }

    return percent;
}

uint8_t app_battery_get_percent(void)
{
    const uint16_t volt = app_battery_measure.currvolt;
    const uint8_t percent = app_battery_get_rounded_percent(volt, 4140);
    BATTERY_TRACE(2,"[BAT_PERCENT] volt=%d percent=%d",volt,percent);
    return percent;
}

/* APP display only: preserve the 0-90% curve and calibrate 100% to 4100mV. */
uint8_t app_battery_get_app_percent(void)
{
    const uint16_t volt = app_battery_measure.currvolt;
    const uint8_t percent = app_battery_get_rounded_percent(volt, 4100);
    BATTERY_TRACE(2,"[BAT_APP_PERCENT] volt=%d percent=%d full_mv=4100",volt,percent);
    return percent;
}

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM) && defined(IBRT) && defined(APP_BATTERY_ENABLE) && defined(IS_BES_BATTERY_MANAGER_ENABLED)
/* HFP follows the same physical-ear percentage and RAM discharge filter
 * as Sparrow 0x31/0x32. Keep the existing local-ear reporting policy. */
uint8_t ntt_hfp_get_app_battery_percent(void)
{
    if (!app_battery_is_measurement_valid())
        return 0xFF;

    return ntt_app_battery_local_apply(app_battery_get_app_percent());
}
#endif

uint8_t app_battery_get_display_percent(void)
{
    uint8_t level =
        aiWangReportNormalLevelHandler(app_battery_measure.currvolt);

    /*
     * 與目前 app_status_battery_report() 的 BLE 顯示規則一致。
     *
     * level 0 -> 10%
     * level 1 -> 20%
     * ...
     * level 8 -> 90%
     * level 9/10 -> 100%
     */
    if (level >= 9)
    {
        return 100;
    }

    return (uint8_t)((level + 1) * 10);
}

void app_battery_notify_peer_percent_changed(void)
{
#if defined(IBRT)
    if (app_ibrt_if_get_ui_role() != TWS_UI_MASTER)
    {
        BATTERY_TRACE(1,
                      "[BAT31] peer update ignored: local is not MASTER");
        return;
    }

    BATTERY_TRACE(1, "[BAT31] peer battery changed -> push");
    sparrow_push_battery_level_notify(false);
#endif
}

void app_battery_notify_tws_slave_disconnected(void)
{
#if defined(IBRT)
    if (app_ibrt_if_get_ui_role() != TWS_UI_MASTER)
    {
        BATTERY_TRACE(1,
                      "[BAT31] slave disconnect ignored: local is not MASTER");
        return;
    }

    BATTERY_TRACE(0, "[BAT31] slave disconnected -> push peer=FF");
    sparrow_push_battery_level_notify(true);
#endif
}

#ifdef BESUI_STEREO_EN
int app_ui_battery_charger_handle_process(void)
{
    return app_battery_charger_handle_process();
}
APP_BATTERY_STATUS_T app_battery_status(void)
{
    return app_battery_measure.status;
}
void app_ui_power_off_event();
#ifdef STEREO_HALL_EN
bool app_ui_charging_io_read(HAL_GPIO_PIN_T hal_pin);
bool app_get_charging_status(void);
#endif
#endif

#ifdef __INTERCONNECTION__
uint8_t* app_battery_get_mobile_support_self_defined_command_p(void)
{
    return &app_battery_measure.isMobileSupportSelfDefinedCommand;
}
#endif

void app_battery_irqhandler(uint16_t irq_val, HAL_GPADC_MV_T volt)
{
    uint8_t i;
    uint32_t meanBattVolt = 0;
    HAL_GPADC_MV_T vbat = volt;
    BATTERY_TRACE(2,"%s %dmv app_vbat_volt_div=%d",__func__, vbat, app_vbat_volt_div);
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
        return;

    /* A real low voltage must never be discarded as an invalid sample.
     * Check before the 2800mV error gate and the five-sample boot average.
     * HAL's error sentinel and a zero ADC sample are not valid voltages. */
    if (vbat != HAL_GPADC_BAD_VALUE && vbat != 0)
    {
        const uint32_t measured_mv = (uint32_t)vbat * app_vbat_volt_div;
        if (measured_mv < NTT_BATTERY_ZERO_PERCENT_MV)
        {
            BATTERY_TRACE(3, "[NTT_PROTECT] LOW_VOLTAGE mv=%u threshold=%u index=%u",
                          measured_mv, NTT_BATTERY_ZERO_PERCENT_MV, app_battery_measure.index);
            app_shutdown_for_protection(NTT_PROTECT_LOW_VOLTAGE, (uint16_t)measured_mv);
            return;
        }
    }
#endif
    if ((vbat == HAL_GPADC_BAD_VALUE) || ((vbat * app_vbat_volt_div) <= APP_BATTERY_ERR_MV))
    {
        app_battery_measure.cb(APP_BATTERY_STATUS_INVALID, vbat);
        return;
    }

#if (defined(BTUSB_AUDIO_MODE) || defined(BTUSB_AUDIO_MODE))
    if(app_usbaudio_mode_on()) return ;
#endif

    app_battery_measure.voltage[app_battery_measure.index++%APP_BATTERY_STABLE_COUNT] = vbat * app_vbat_volt_div;
    if (app_battery_measure.index >= APP_BATTERY_STABLE_COUNT)
    {
        for (i=0; i<APP_BATTERY_STABLE_COUNT; i++)
        {
            meanBattVolt += app_battery_measure.voltage[i];
        }
        meanBattVolt /= APP_BATTERY_STABLE_COUNT;
        if (app_battery_measure.cb)
        {
            if (meanBattVolt>app_battery_measure.highvolt)
            {
                app_battery_measure.cb(APP_BATTERY_STATUS_OVERVOLT, meanBattVolt);
            }
            else if((meanBattVolt>app_battery_measure.pdvolt) && (meanBattVolt<app_battery_measure.lowvolt))
            {
                app_battery_measure.cb(APP_BATTERY_STATUS_UNDERVOLT, meanBattVolt);
            }
            else if(meanBattVolt<app_battery_measure.pdvolt)
            {
                app_battery_measure.cb(APP_BATTERY_STATUS_PDVOLT, meanBattVolt);
            }
            else
            {
                app_battery_measure.cb(APP_BATTERY_STATUS_NORMAL, meanBattVolt);
            }
        }
    }
    else
    {
        int8_t level = 0;
        meanBattVolt = vbat * app_vbat_volt_div;
        level = (meanBattVolt-APP_BATTERY_PD_MV)/APP_BATTERY_MV_BASE;

        if (level<APP_BATTERY_LEVEL_MIN)
            level = APP_BATTERY_LEVEL_MIN;
        if (level>APP_BATTERY_LEVEL_MAX)
            level = APP_BATTERY_LEVEL_MAX;

        app_battery_measure.currvolt = meanBattVolt;
#ifdef __INTERCONNECTION__
        APP_BATTERY_INFO_T* pBatteryInfo = (APP_BATTERY_INFO_T*)&app_battery_measure.currentBatteryInfo;
        pBatteryInfo->batteryLevel = level;
#else
        app_battery_measure.currlevel = level;
#endif
#if defined(BESUI_TWS_EN)
        app_battery_measure.currlevel = app_battery_level_tran_process(app_battery_measure.currvolt);
        BATTERY_TRACE(1, "[UIBAT]%s app_battery_measure.currlevel %d", __func__, app_battery_measure.currlevel);
#elif defined(BESUI_STEREO_EN)
        app_battery_measure.currlevel = stereo_battery_level_process(app_battery_measure.status, app_battery_measure.currvolt);
        BATTERY_TRACE(1, "[UIBAT]%s app_battery_measure.currlevel %d", __func__, app_battery_measure.currlevel);
#endif
    }

    if (!g_battery_measure_valid)
    {
        BATTERY_TRACE(3,"[BAT_FIRST_ADC] index=%d mean=%d valid=%d",app_battery_measure.index,meanBattVolt,g_battery_measure_valid);
    }

#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
    user_bat_volt_set(app_battery_measure.currvolt);
    if (app_battery_measure.index > APP_BATTERY_STABLE_COUNT)
        besui_system_info_trace();
#endif
}

#ifdef BESUI_TWS_EN
void app_battery_clear_index(void)
{
    app_battery_measure.index = 0;
}
#endif

#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
void besui_bat_timer_restart(void)
{
    osTimerStop(app_battery_timer);
    osTimerStart(app_battery_timer, 50);
}
#endif

static void app_battery_timer_start(enum APP_BATTERY_MEASURE_PERIODIC_T periodic)
{
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
        return;
#endif

    uint32_t periodic_millisec = 0;
    /*
    * NTT Battery Boot Fast Measurement Protection
    *
    * Keep 200ms ADC sampling until the first valid
    * battery voltage has been processed.
    */
    if (!g_battery_measure_valid &&
        periodic == APP_BATTERY_MEASURE_PERIODIC_NORMAL &&
        app_battery_measure.periodic == APP_BATTERY_MEASURE_PERIODIC_FAST)
    {
        BATTERY_TRACE(3,"[BAT_FAST_PROTECT] keep FAST index=%d valid=%d",app_battery_measure.index,g_battery_measure_valid);
        return;
    }

    BATTERY_TRACE(4,"[BAT_TIMER] request=%d current=%d index=%d valid=%d",
        periodic,app_battery_measure.periodic,app_battery_measure.index,g_battery_measure_valid);

    if (app_battery_measure.periodic != periodic){
        app_battery_measure.periodic = periodic;
        switch (periodic)
        {
            case APP_BATTERY_MEASURE_PERIODIC_FAST:
                periodic_millisec = APP_BATTERY_MEASURE_PERIODIC_FAST_MS;
                break;
            case APP_BATTERY_MEASURE_PERIODIC_CHARGING:
                periodic_millisec = APP_BATTERY_CHARGING_PERIODIC_MS;
                break;
            case APP_BATTERY_MEASURE_PERIODIC_NORMAL:
                periodic_millisec = APP_BATTERY_MEASURE_PERIODIC_NORMAL_MS;
                break;
            default:
                break;
        }
        osTimerStop(app_battery_timer);
        osTimerStart(app_battery_timer, periodic_millisec);
    }
}

static void app_battery_timer_handler(void const *param)
{
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
        return;
#endif
#ifdef CHARGER_1802
    charger_vbat_div_adc_enable(true);
    hal_gpadc_open(HAL_GPADC_CHAN_5, HAL_GPADC_ATP_ONESHOT, app_battery_irqhandler);
#else
    hal_gpadc_open(app_vbat_ch, HAL_GPADC_ATP_ONESHOT, app_battery_irqhandler);
#endif
}

static void app_battery_event_process(enum APP_BATTERY_STATUS_T status, APP_BATTERY_MV_T volt)
{
    uint32_t app_battevt;
    APP_MESSAGE_BLOCK msg;

    BATTERY_TRACE(3,"%s %d,Voltage : %dmV",__func__, status, volt);
    msg.mod_id = APP_MODULE_BATTERY;
#if defined(USE_BASIC_THREADS)
    msg.mod_level = APP_MOD_LEVEL_0;
#endif
    APP_BATTERY_SET_MESSAGE(app_battevt, status, volt);
    msg.msg_body.message_id = app_battevt;
    msg.msg_body.message_ptr = (uint32_t)NULL;
    app_mailbox_put(&msg);

}

#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
/*
 * One prompt request per TWS pair per 300 seconds. The original UNDERVOLT
 * ADC decision is the source of truth; percentages are not reinterpreted.
 * All state and playback requests run in APP_MODULE_BATTERY. TWS RX and
 * timer callbacks only post mailbox events. The other ear mirrors the
 * remaining interval so that the schedule follows the UI Master.
 */
#define NTT_LOW_BAT_INTERVAL_MS       300000U
#define NTT_LOW_BAT_PEER_STALE_MS      35000U
#define NTT_LOW_BAT_ROLE_RETRY_MS       1000U
#define NTT_LOW_BAT_IDLE_SYNC_MS      120000U
#define NTT_LOW_BAT_STATE_VALID       0x8000U
#define NTT_LOW_BAT_STATE_LOW         0x4000U
#define NTT_LOW_BAT_STATE_OWNER       0x2000U
#define NTT_LOW_BAT_REMAIN_MASK       0x0FFFU
#define NTT_LOW_BAT_REMAIN_UNIT_MS       100U
#define NTT_LOW_BAT_EVT_PEER           0xFEU
#define NTT_LOW_BAT_EVT_TIMER          0xFDU

static volatile bool ntt_low_bat_enabled = false;
static bool ntt_low_bat_local_known = false;
static bool ntt_low_bat_local_low = false;
static bool ntt_low_bat_peer_known = false;
static bool ntt_low_bat_peer_low = false;
static bool ntt_low_bat_armed = false;
static bool ntt_low_bat_owner_last = false;
static bool ntt_low_bat_role_known = false;
static bool ntt_low_bat_role_guard = false;
static uint32_t ntt_low_bat_role_guard_until = 0;
static uint32_t ntt_low_bat_peer_tick = 0;
static uint32_t ntt_low_bat_deadline = 0;
static bool ntt_low_bat_tx_valid = false;
static uint16_t ntt_low_bat_last_tx_state = 0;
static uint32_t ntt_low_bat_last_tx_tick = 0;
static osTimerId ntt_low_bat_prompt_timer = NULL;

static void ntt_low_bat_post_event(uint32_t event, uint16_t value)
{
    if (!ntt_low_bat_enabled)
        return;
    APP_MESSAGE_BLOCK msg = {};
    msg.mod_id = APP_MODULE_BATTERY;
#if defined(USE_BASIC_THREADS)
    msg.mod_level = APP_MOD_LEVEL_0;
#endif
    APP_BATTERY_SET_MESSAGE(msg.msg_body.message_id, event, value);
    app_mailbox_put(&msg);
}

static void ntt_low_bat_prompt_timer_cb(void const *argument)
{
    (void)argument;
    ntt_low_bat_post_event(NTT_LOW_BAT_EVT_TIMER, 0);
}
osTimerDef(NTT_LOW_BAT_PROMPT_TIMER, ntt_low_bat_prompt_timer_cb);

void ntt_low_bat_prompt_peer_rx(uint16_t state)
{
    /* Use the existing app thread, not the TWS receive thread, for media. */
    ntt_low_bat_post_event(NTT_LOW_BAT_EVT_PEER, state);
}

static uint32_t ntt_low_bat_remaining_ms(uint32_t now)
{
    if (!ntt_low_bat_armed)
        return 0;
    const int32_t delta = (int32_t)(ntt_low_bat_deadline - now);
    if (delta <= 0)
        return 0;
    const uint32_t remain = TICKS_TO_MS((uint32_t)delta);
    return remain ? remain : 1U;
}

static bool ntt_low_bat_local_available(void)
{
    return ntt_low_bat_enabled && ntt_low_bat_local_known &&
           !app_battery_is_charging() &&
           ntt_case_state_get_local() != NTT_CASE_STATE_IN_CASE;
}

static void ntt_low_bat_publish(void)
{
    if (!ntt_low_bat_enabled || !ntt_low_bat_local_known ||
        !bts_tws_if_is_tws_link_connected())
        return;
    const uint32_t now = hal_sys_timer_get();
    const uint32_t remain = ntt_low_bat_remaining_ms(now);
    uint16_t state = NTT_LOW_BAT_STATE_VALID |
        (uint16_t)((remain + NTT_LOW_BAT_REMAIN_UNIT_MS - 1U) /
                   NTT_LOW_BAT_REMAIN_UNIT_MS);
    if (ntt_low_bat_local_available() && ntt_low_bat_local_low)
        state |= NTT_LOW_BAT_STATE_LOW;
    if (app_ibrt_if_get_ui_role() == TWS_UI_MASTER)
        state |= NTT_LOW_BAT_STATE_OWNER;
    /* Active sessions refresh on existing ADC events. Idle unchanged
     * states are sent at most once per 120 seconds. */
    if (!(state & NTT_LOW_BAT_STATE_LOW) && !remain &&
        ntt_low_bat_tx_valid && ntt_low_bat_last_tx_state == state &&
        (uint32_t)(now - ntt_low_bat_last_tx_tick) <
            MS_TO_TICKS(NTT_LOW_BAT_IDLE_SYNC_MS))
        return;
    if (ntt_low_bat_prompt_tws_send(state))
    {
        ntt_low_bat_tx_valid = true;
        ntt_low_bat_last_tx_state = state;
        ntt_low_bat_last_tx_tick = now;
    }
}

static void ntt_low_bat_timer_stop(void)
{
    if (ntt_low_bat_prompt_timer != NULL)
        osTimerStop(ntt_low_bat_prompt_timer);
}

static void ntt_low_bat_timer_arm(uint32_t delay_ms)
{
    if (ntt_low_bat_prompt_timer == NULL)
        ntt_low_bat_prompt_timer =
            osTimerCreate(osTimer(NTT_LOW_BAT_PROMPT_TIMER), osTimerOnce, NULL);
    if (ntt_low_bat_prompt_timer != NULL)
        osTimerStart(ntt_low_bat_prompt_timer, delay_ms ? delay_ms : 1U);
    /* A failed timer allocation still retries on the existing ADC events. */
}

static void ntt_low_bat_prompt_service(bool publish)
{
    if (!ntt_low_bat_enabled)
        return;
    const uint32_t now = hal_sys_timer_get();
    const bool linked = bts_tws_if_is_tws_link_connected();
    if (!linked)
        ntt_low_bat_tx_valid = false;
    if (!linked || (ntt_low_bat_peer_known &&
        (uint32_t)(now - ntt_low_bat_peer_tick) > MS_TO_TICKS(NTT_LOW_BAT_PEER_STALE_MS)))
    {
        ntt_low_bat_peer_known = false;
        ntt_low_bat_peer_low = false;
    }

    const bool local_available = ntt_low_bat_local_available();
    const bool local_low = local_available && ntt_low_bat_local_low;
    const bool peer_low = linked && ntt_low_bat_peer_known &&
        ntt_low_bat_peer_low && ntt_case_state_get_peer() != NTT_CASE_STATE_IN_CASE;
    const bool active = local_low || peer_low;
    const bool owner = !linked || app_ibrt_if_get_ui_role() == TWS_UI_MASTER;

    if (!ntt_low_bat_role_known || owner != ntt_low_bat_owner_last)
    {
        /* Give an in-flight old-Master cooldown a short chance to arrive
         * if the role changes at the exact expiry. Do not restart 300s. */
        ntt_low_bat_role_guard = ntt_low_bat_role_known && owner && linked;
        ntt_low_bat_role_guard_until = now + MS_TO_TICKS(NTT_LOW_BAT_ROLE_RETRY_MS);
        ntt_low_bat_role_known = true;
        ntt_low_bat_owner_last = owner;
        ntt_low_bat_tx_valid = false;
        BATTERY_TRACE(2, "[NTT_LOW_BAT] OWNER=%d remain_ms=%u",
            owner, (unsigned)ntt_low_bat_remaining_ms(now));
        publish = true;
    }
    if (!linked || !owner ||
        (int32_t)(ntt_low_bat_role_guard_until - now) <= 0)
        ntt_low_bat_role_guard = false;

    if (!active)
    {
        if (ntt_low_bat_armed)
            BATTERY_TRACE(0, "[NTT_LOW_BAT] STOP no active low battery");
        ntt_low_bat_armed = false;
        ntt_low_bat_timer_stop();
    }
    else if (!local_available)
    {
        /* In-box or charging ears never originate playback. Preserve the
         * mirrored deadline for a peer that remains out of the case. */
        ntt_low_bat_timer_stop();
    }
    else
    {
        const uint32_t remain = ntt_low_bat_remaining_ms(now);
        if (owner && (!ntt_low_bat_armed || remain == 0))
        {
            if (ntt_low_bat_role_guard)
            {
                BATTERY_TRACE(0, "[NTT_LOW_BAT] ROLE_GUARD wait for cooldown");
                ntt_low_bat_timer_arm(NTT_LOW_BAT_ROLE_RETRY_MS);
                if (publish)
                    ntt_low_bat_publish();
                return;
            }
            /* Recheck ownership before requesting the existing sync prompt. */
            if (!bts_tws_if_is_tws_link_connected() ||
                app_ibrt_if_get_ui_role() == TWS_UI_MASTER)
            {
                ntt_low_bat_armed = true;
                ntt_low_bat_deadline = hal_sys_timer_get() +
                    MS_TO_TICKS(NTT_LOW_BAT_INTERVAL_MS);
                BATTERY_TRACE(3, "[NTT_LOW_BAT] PROMPT_REQUEST local=%d peer=%d interval_ms=%u",
                    local_low, peer_low, (unsigned)NTT_LOW_BAT_INTERVAL_MS);
                /* Publish the new cooldown before handing the prompt to the
                 * existing TWS media queue; no separate peer play request. */
                ntt_low_bat_publish();
                media_PlayAudio(AUD_ID_BT_BATTERY_LOW, 0);
                ntt_low_bat_timer_arm(ntt_low_bat_remaining_ms(hal_sys_timer_get()));
                return;
            }
        }
        /* The Slave keeps the deadline but cannot generate a second prompt.
         * If it becomes Master around expiry, the short retry resumes it. */
        ntt_low_bat_timer_arm(remain ? remain : NTT_LOW_BAT_ROLE_RETRY_MS);
    }
    if (publish)
        ntt_low_bat_publish();
}

static void ntt_low_bat_prompt_on_sample(uint32_t status)
{
    const bool low = (status == APP_BATTERY_STATUS_UNDERVOLT) &&
        !app_battery_is_charging() &&
        ntt_case_state_get_local() != NTT_CASE_STATE_IN_CASE;
    if (!ntt_low_bat_local_known || low != ntt_low_bat_local_low)
    {
        BATTERY_TRACE(2, "[NTT_LOW_BAT] LOCAL_LOW=%d remain_ms=%u",
            low, (unsigned)ntt_low_bat_remaining_ms(hal_sys_timer_get()));
    }
    ntt_low_bat_local_known = true;
    ntt_low_bat_local_low = low;
    ntt_low_bat_prompt_service(true);
}

static void ntt_low_bat_prompt_on_peer(uint16_t state)
{
    if (!ntt_low_bat_enabled)
        return;
    if (state == 0 || !bts_tws_if_is_tws_link_connected())
    {
        ntt_low_bat_tx_valid = false;
        ntt_low_bat_peer_known = false;
        ntt_low_bat_peer_low = false;
        ntt_low_bat_prompt_service(false);
        return;
    }
    const uint32_t units = state & NTT_LOW_BAT_REMAIN_MASK;
    if (!(state & NTT_LOW_BAT_STATE_VALID) || (state & 0x1000U) ||
        units > NTT_LOW_BAT_INTERVAL_MS / NTT_LOW_BAT_REMAIN_UNIT_MS)
        return;

    const uint32_t now = hal_sys_timer_get();
    const bool low = (state & NTT_LOW_BAT_STATE_LOW) != 0;
    if (!ntt_low_bat_peer_known || low != ntt_low_bat_peer_low)
    {
        BATTERY_TRACE(2, "[NTT_LOW_BAT] PEER_LOW=%d remain_ms=%u",
            low, (unsigned)ntt_low_bat_remaining_ms(now));
    }
    ntt_low_bat_peer_known = true;
    ntt_low_bat_peer_low = low;
    ntt_low_bat_peer_tick = now;

    const uint32_t incoming_ms = units * NTT_LOW_BAT_REMAIN_UNIT_MS;
    const uint32_t current_ms = ntt_low_bat_remaining_ms(now);
    /* A Master snapshot carries the latest cooldown. A Slave snapshot
     * may seed a newly promoted Master only when it has no schedule.
     * Ignore sub-200ms rounding/transport jitter to avoid deadline creep. */
    if (incoming_ms && (!ntt_low_bat_armed ||
        ((state & NTT_LOW_BAT_STATE_OWNER) && incoming_ms > current_ms + 200U)))
    {
        ntt_low_bat_armed = true;
        ntt_low_bat_deadline = now + MS_TO_TICKS(incoming_ms);
        BATTERY_TRACE(1, "[NTT_LOW_BAT] SYNC_REMAIN=%u", (unsigned)incoming_ms);
    }
    ntt_low_bat_prompt_service(false);
}
#endif /* NTT_LOW_BAT_PROMPT_SYNC_ENABLED */

#ifdef BT_BUILD_WITH_CUSTOMER_HOST
int app_status_battery_report(uint8_t level)
{
    return 0;
}
#else
int app_status_battery_report(uint8_t level)
{
    /* HFP battery level only supports 0~9 */
    uint8_t hfp_level = (level >= 9) ? 9 : level;

    BATTERY_TRACE(2,"%s level=%d hfp_level=%d",
                  __func__, level, hfp_level);

#if defined(APP_10_SECOND_TIMER_EN)
    app_10_second_timer_check();
#endif

    if (app_is_stack_ready())
    {
#if defined(SUPPORT_BATTERY_REPORT) || defined(SUPPORT_HF_INDICATORS)

#if defined(IBRT)
        uint8_t hfp_device = app_bt_audio_get_curr_hfp_device();
        struct BT_DEVICE_T *curr_device = app_bt_get_device(hfp_device);

        if (curr_device->hf_conn_flag)
        {
            BATTERY_TRACE(0,"[PHONE_CONNECTED] request case battery");
            //wired_uart_mobile_connected_get_box_battery();

            BATTERY_TRACE(2,
                          "[BATT] HFP connected raw=%d report=%d",
                          level,
                          hfp_level);

            app_hfp_set_battery_level(hfp_level);
        }
        else
        {
#if defined(BLE_BATT_ENABLE)

            /* System BAS is a single phone-display value, not Sparrow
             * 0x31/0x32. Match HFP even before the HFP profile connects. */
            uint8_t percent =
                (level >= 9) ? 100 : ((level + 1) * 10);

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM) && defined(IBRT) && defined(APP_BATTERY_ENABLE) && defined(IS_BES_BATTERY_MANAGER_ENABLED)
            const uint8_t app_percent = ntt_hfp_get_app_battery_percent();
            if (app_percent <= 100)
            {
                const uint8_t legacy_level = app_percent == 0 ? 0 :
                                             (uint8_t)((app_percent - 1) / 10);
                percent = (uint8_t)((legacy_level + 1) * 10);
            }
            else
            {
                percent = 0xFF;
            }
#endif

            DEBUG_WARNING(0,
                          "[BLE_BATT][STATUS] level=%d percent=%d",
                          level,
                          percent);

            if (percent <= 100)
            {
                for (int i = 0; i < BT_DEVICE_NUM; i++)
                {
                    DEBUG_WARNING(0,
                                  "[BLE_BATT][STATUS] dev=%d report=%d%%",
                                  i,
                                  percent);

                    app_ble_report_battery_level(i, percent);
                }
            }

#endif
        }

#elif defined(BT_HFP_SUPPORT)

        app_hfp_set_battery_level(hfp_level);

#endif

#else

        BATTERY_TRACE(1,
                      "[%s] Can not enable SUPPORT_BATTERY_REPORT",
                      __func__);

#endif

        bes_bt_osapi_notify_evm();
    }

    return 0;
}
#endif

bool app_battery_is_measurement_valid(void)
{
    return g_battery_measure_valid;
}

static bool g_battery_full_charged = false;

int app_battery_handle_process_normal(uint32_t status,  union APP_BATTERY_MSG_PRAMS prams)
{
    BATTERY_TRACE(0,"app_battery_handle_process_normal status = %d",status);
    BATTERY_TRACE(5,"[BAT_PROCESS] status=%d prams.volt=%d currvolt=%d valid=%d charger=%d",
                    status,
                    prams.volt,
                    app_battery_measure.currvolt,
                    g_battery_measure_valid,
                    app_battery_is_charging());

    int8_t level = 0;
    switch (status)
    {
        case APP_BATTERY_STATUS_UNDERVOLT:
        {
            BATTERY_TRACE(1, "UNDERVOLT:%d", prams.volt);

            app_status_indication_set(
                APP_STATUS_INDICATION_CHARGENEED);

            /*
            * Check whether Master should be switched
            * to the higher-battery peer.
            */
            /* The shared check runs below after the valid ADC update. */

        #if defined(MEDIA_PLAYER_SUPPORT) && !defined(NTT_LOW_BAT_PROMPT_SYNC_ENABLED)

            /*
            * Battery check runs every 10 seconds.
            * Play immediately on first low-battery detection,
            * then repeat every 5 minutes.
            */
            if (g_low_bat_voice_first)
            {
                g_low_bat_voice_first = false;
                g_low_bat_voice_count = 0;

                BATTERY_TRACE(1,
                            "[LOW_BAT] first play, volt=%d",
                            prams.volt);

                media_PlayAudio(
                    AUD_ID_BT_BATTERY_LOW,
                    0);
            }
            else
            {
                g_low_bat_voice_count++;

                if (g_low_bat_voice_count >=
                    LOW_BAT_VOICE_INTERVAL_COUNT)
                {
                    g_low_bat_voice_count = 0;

                    BATTERY_TRACE(1,
                                "[LOW_BAT] 5min repeat play, volt=%d",
                                prams.volt);

                    media_PlayAudio(
                        AUD_ID_BT_BATTERY_LOW,
                        0);
                }
            }

        #endif
        }
    // FALLTHROUGH
            // FALLTHROUGH
        case APP_BATTERY_STATUS_NORMAL:
        case APP_BATTERY_STATUS_OVERVOLT:
        {
            /*
            * Reset low-battery voice state only when
            * battery is no longer under-voltage.
            */
#ifndef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
            if (status != APP_BATTERY_STATUS_UNDERVOLT)
            {
                g_low_bat_voice_count = 0;
                g_low_bat_voice_first = true;
            }
#endif

            /*
            * prams.volt is an actual ADC measurement.
            * From this point battery voltage can be used for reporting.
            */
            app_battery_measure.currvolt = prams.volt;

            if (!g_battery_measure_valid)
            {
                g_battery_measure_valid = true;

                BATTERY_TRACE(2,
                            "[BAT_VALID] first ADC valid, volt=%d",
                            app_battery_measure.currvolt);
            }              

            level =
                (prams.volt - APP_BATTERY_PD_MV) /
                APP_BATTERY_MV_BASE;

            if (level < APP_BATTERY_LEVEL_MIN)
            {
                level = APP_BATTERY_LEVEL_MIN;
            }

            if (level > APP_BATTERY_LEVEL_MAX)
            {
                level = APP_BATTERY_LEVEL_MAX;
            }

            /*
            * App 與 TWS Peer 使用精細的 0～100%。
            */
            /*
            * App and TWS Peer use precise 0~100% battery level.
            */
            uint8_t app_percent = app_battery_get_precise_percent();

#if defined(IBRT)
        {
            static int16_t last_sync_percent = -1;

            /*
            * 0xFF means battery ADC is not valid yet.
            * Never synchronize the boot default battery value.
            */
            if ((app_percent != 0xFF) &&
                (app_percent <= 100) &&
                (last_sync_percent != app_percent))
            {
                last_sync_percent = app_percent;

                app_ibrt_customif_cmd_sync_battery_level(
                    app_percent);

                BATTERY_TRACE(1,
                            "[BAT_SYNC] percent=%d",
                            app_percent);

                /* APP 0x31 is checked on every valid ADC event below.
                 * Do not gate it on the truncated raw TWS percentage. */
            }
            else if (app_percent == 0xFF)
            {
                BATTERY_TRACE(0,
                            "[BAT_SYNC] skip - battery not valid");
            }

            /* The idle policy retains <=75%; the active HFP policy
             * can continue after a role swap even above that threshold.
             * The check owns its gates and shared pending state. */
            if (app_percent <= 100)
            {
                ntt_low_battery_role_switch_check(app_percent);
            }
        }
#endif

        #ifdef __INTERCONNECTION__

            APP_BATTERY_INFO_T *pBatteryInfo;

            pBatteryInfo =
                (APP_BATTERY_INFO_T *)
                &app_battery_measure.currentBatteryInfo;

            pBatteryInfo->batteryLevel = level;

            if (level == APP_BATTERY_LEVEL_MAX)
            {
                level = 9;
            }
            else
            {
                level /= 10;
            }

        #else

        #ifdef BESUI_TWS_EN
            level = app_battery_level_tran_process(app_battery_measure.currvolt);
            app_battery_measure.currlevel = level;
            app_battery_low_voice_enable_set(app_battery_measure.currlevel);
            level = app_battery_level_compare();
            app_battery_low_voice_play_process();
        #ifdef BATTERY_SWITCH_ROLE_EN
            BATTERY_TRACE(0, "[BAT_ROLE] call besui_battery_role_switch");
            besui_battery_role_switch();
        #endif

        #else

        #if defined(BESUI_STEREO_EN)
            level = stereo_battery_level_process(app_battery_measure.status,app_battery_measure.currvolt);
        #endif

            app_battery_measure.currlevel = level;

        #endif
        #endif

            /*
            * 手機 HFP 使用 0～9 level。
            */
            level = aiWangReportNormalLevelHandler(app_battery_measure.currvolt);
            app_status_battery_report(level);

            break;
        }

        case APP_BATTERY_STATUS_PDVOLT:
        #ifndef BT_USB_AUDIO_DUAL_MODE
        {
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
            /* Defensive fallback for a PDVOLT event from the legacy path. */
            app_shutdown_for_protection(NTT_PROTECT_LOW_VOLTAGE, prams.volt);
            return 0;
#else
            BATTERY_TRACE(2,"[NTT_LOW_BAT] PDVOLT=%d <= %d -> latch=1 + poweroff prompt",prams.volt,APP_BATTERY_PD_MV);
            if (ntt_low_bat_poweroff_timer == NULL)
            {
                ntt_low_bat_poweroff_timer = osTimerCreate(osTimer(NTT_LOW_BAT_POWEROFF_TIMER),osTimerOnce,NULL);
            }
            /*
            * Prevent repeated low-voltage reboot.
            */
            app_ui_user_role_switch(false);
            pmu_ntt_case_closed_latch_set(true);
            BATTERY_TRACE(1,"[NTT_LOW_BAT] latch=1, play POWER_OFF prompt");            

            /*
            * Play POWER_OFF prompt first.
            *
            * Existing log:
            * media_PlayAudio,id:1
            * aud_id:f001 [POWER_OFF]
            */
            //media_PlayAudio(AUD_ID_POWER_OFF,0);
            osTimerStop(app_battery_timer);
            /*
            * Give prompt enough time to finish before shutdown.
            */
            if (ntt_low_bat_poweroff_timer != NULL)
            {
                osTimerStop(ntt_low_bat_poweroff_timer);
                osTimerStart(ntt_low_bat_poweroff_timer,NTT_LOW_BAT_POWEROFF_DELAY_MS);
                BATTERY_TRACE(1,"[NTT_LOW_BAT] shutdown delayed %d ms",NTT_LOW_BAT_POWEROFF_DELAY_MS);
            }
            else
            {
                /*
                * Fallback: timer creation failed.
                */
                BATTERY_TRACE(0,"[NTT_LOW_BAT] timer NULL -> shutdown directly");
        #if defined(BESUI_TWS_EN)
                app_ui_shutdown();
        #else
                app_shutdown();
        #endif
            }
#endif

            break;
        }
        #endif
        case APP_BATTERY_STATUS_CHARGING:
            BATTERY_TRACE(4,"[BAT_CHG] evt=%d charger=%d volt=%d level=%d",
                status,
                prams.charger,
                app_battery_measure.currvolt,
                app_battery_measure.currlevel);

            BATTERY_TRACE(1,"CHARGING-->APP_BATTERY_CHARGER :%d",prams.charger);
            BATTERY_TRACE(1,"CHARGING-->APP_BATTERY_CHARGER :%d full=%d",prams.charger,g_battery_full_charged);

            {
                bool case_closed_latched = pmu_ntt_case_closed_latch_get();

                if (case_closed_latched)
                {
                    BATTERY_TRACE(4,"[POWER_OFF] CASE_CLOSED latch=1 charger=%d full=%d case=%d pending=%d -> keep current shutdown state",
                        prams.charger,
                        g_battery_full_charged,
                        ntt_case_state_get_local(),
                        ntt_charging_pwron_pending_shutdown);

                    if (g_ntt_case_shutdown_started)
                    {
                        BATTERY_TRACE(0,"[POWER_OFF] CASE_CLOSED shutdown already started -> skip timer restore");
                    }
                    else if (!ntt_charging_pwron_pending_shutdown)
                    {
                        BATTERY_TRACE(0,"[POWER_OFF] CASE_CLOSED latch=1 but pending=0 -> restore shutdown timer");

                        ntt_charging_pwron_pending_shutdown = true;
                        earBudsCloseOff_PogonIn_StartTimer();
                    }
                }
                else if ((ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE) && ((prams.charger == 1) || g_battery_full_charged))
                {
                    BATTERY_TRACE(3,"[POWER_OFF] IN_CASE charger=%d full=%d latch=0 -> start timer",prams.charger,g_battery_full_charged);

                    if (!ntt_charging_pwron_pending_shutdown)
                    {
                        ntt_charging_pwron_pending_shutdown = true;
                        earBudsCloseOff_PogonIn_StartTimer();
                    }
                }
                else if ((prams.charger == 0) && !g_battery_full_charged)
                {
                    BATTERY_TRACE(3,"[POWER_OFF] charger=0 and not full latch=0 case=%d -> cancel shutdown timer",ntt_case_state_get_local());
                    ntt_charging_pwron_pending_shutdown = false;
                    earBudsCloseOff_PogonIn_StopTimer();

#ifdef IBRT
                    g_pogonin_role_switch_requested = false;
                    g_pogonin_role_switch_wait_count = 0;
                    ntt_case_close_role_switch_reset();
#endif
                }
            }

            if (prams.charger == APP_BATTERY_CHARGER_PLUGIN)
            {
#ifdef BT_USB_AUDIO_DUAL_MODE
                BATTERY_TRACE(1,"%s:PLUGIN.",__func__);
                btusb_switch(BTUSB_MODE_USB);
#else

#if CHARGER_PLUGINOUT_RESET
                // app_reset();
#else
                app_battery_measure.status = APP_BATTERY_STATUS_CHARGING;
#endif
#endif
            }
            break;
        case APP_BATTERY_STATUS_INVALID:
        default:
            break;
    }

    app_battery_timer_start(APP_BATTERY_MEASURE_PERIODIC_NORMAL);
    return 0;
}

int app_battery_handle_process_charging(uint32_t status,  union APP_BATTERY_MSG_PRAMS prams)
{
    uint8_t level = 0;
#if defined(BESUI_TWS_EN)
#error BESUI_TWS_EN
    BATTERY_TRACE(1,"[UIBAT] status = %d, volt %d",status, prams.volt);
    app_battery_level_tran_process(prams.volt);
#elif defined(BESUI_STEREO_EN)
#error BESUI_STEREO_EN
    level = stereo_battery_level_process(status, prams.volt);
    BATTERY_TRACE(1,"[UIBAT] status=%d, volt=%d, level=%d",status, prams.volt, level);
#endif
    switch (status)
    {
        case APP_BATTERY_STATUS_OVERVOLT:
        case APP_BATTERY_STATUS_NORMAL:
        case APP_BATTERY_STATUS_UNDERVOLT:
        {
            /*
            * prams.volt comes from the completed ADC measurement path.
            * At this point the battery voltage is valid for APP/TWS reporting.
            */
            app_battery_measure.currvolt = prams.volt;

            if (!g_battery_measure_valid)
            {
                g_battery_measure_valid = true;
                BATTERY_TRACE(2,"[BAT_VALID] first charging ADC valid, volt=%d",app_battery_measure.currvolt);
            }

            level = aiWangReportNormalLevelHandler(app_battery_measure.currvolt);
            BATTERY_TRACE(4,"[UIBAT] status=%d volt=%d level=%d valid=%d",status,prams.volt,level,g_battery_measure_valid);
            app_status_battery_report(level/*prams.volt*/);

            break;
        }
        case APP_BATTERY_STATUS_CHARGING:
            BATTERY_TRACE(1,"[UIBAT] CHARGING:%d", prams.charger);
            if (prams.charger == APP_BATTERY_CHARGER_PLUGOUT)
            {
#ifndef BT_USB_AUDIO_DUAL_MODE
#if CHARGER_PLUGINOUT_RESET
                BATTERY_TRACE(0,"CHARGING-->RESET");
                osTimerStop(app_battery_timer);
                //app_shutdown();
                app_reset();
#else
                app_battery_measure.status = APP_BATTERY_STATUS_NORMAL;
#endif
#endif
            }
            else if (prams.charger == APP_BATTERY_CHARGER_PLUGIN)
            {
#if defined(BT_USB_AUDIO_DUAL_MODE)
                BATTERY_TRACE(1,"%s:PLUGIN.", __func__);
                btusb_switch(BTUSB_MODE_USB);
#endif
                BATTERY_TRACE(1,"%s:PLUGIN.", __func__);
                osTimerStop(app_battery_timer);
            }
            break;
        case APP_BATTERY_STATUS_INVALID:
        default:
        	BATTERY_TRACE(0,"[UIBAT] APP_BATTERY_STATUS_INVALID");
            break;
    }

    if (app_battery_charger_handle_process()<=0)
    {
        if (app_status_indication_get() != APP_STATUS_INDICATION_FULLCHARGE)
        {
            BATTERY_TRACE(1,"FULL_CHARGING:%d", app_battery_measure.currvolt);
#ifdef BESUI_TWS_EN
            besui_bat_full_sta_set(true);
#endif
#if (!defined(BESUI_TWS_EN) && !defined(BESUI_STEREO_EN))
            app_status_indication_set(APP_STATUS_INDICATION_FULLCHARGE);
#ifdef MEDIA_PLAYER_SUPPORT
#if defined(BT_USB_AUDIO_DUAL_MODE) || defined(IBRT)
#else
            media_PlayAudio(AUD_ID_BT_CHARGE_FINISH, 0);
#endif
#endif
#endif
        }
    }
    app_battery_timer_start(APP_BATTERY_MEASURE_PERIODIC_CHARGING);
    return 0;
}

extern "C"     bool pmu_ana_volt_is_high(void);
static int app_battery_handle_process(APP_MESSAGE_BODY *msg_body)
{
    uint8_t status;
    union APP_BATTERY_MSG_PRAMS msg_prams;

    APP_BATTERY_GET_STATUS(msg_body->message_id, status);
    APP_BATTERY_GET_PRAMS(msg_body->message_id, msg_prams.prams);

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
        return 0;
    /* Also catch legacy queued PDVOLT events in either battery state. */
    if (status == APP_BATTERY_STATUS_PDVOLT)
    {
        app_shutdown_for_protection(NTT_PROTECT_LOW_VOLTAGE, msg_prams.volt);
        return 0;
    }
#endif

#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
    if (status == NTT_LOW_BAT_EVT_PEER)
    {
        ntt_low_bat_prompt_on_peer(msg_prams.prams);
        return 0;
    }
    if (status == NTT_LOW_BAT_EVT_TIMER)
    {
        ntt_low_bat_prompt_service(false);
        return 0;
    }
#endif

    uint32_t generatedSeed = hal_sys_timer_get();
    for (uint8_t index = 0; index < sizeof(bt_global_addr); index++)
    {
        generatedSeed ^= (((uint32_t)(bt_global_addr[index])) << (hal_sys_timer_get() & 0xF));
    }
    srand(generatedSeed);


    if (status == APP_BATTERY_STATUS_PLUGINOUT)
    {
        app_battery_pluginout_debounce_start();
    }
    else
    {
#ifdef IBRT
        const bool voltage_sample =
            (status == APP_BATTERY_STATUS_NORMAL ||
             status == APP_BATTERY_STATUS_OVERVOLT ||
             status == APP_BATTERY_STATUS_UNDERVOLT);
        if (voltage_sample)
            ntt_app_battery_case_contact_check();
#endif
        switch (app_battery_measure.status)
        {
            case APP_BATTERY_STATUS_NORMAL:
                app_battery_handle_process_normal((uint32_t)status, msg_prams);

#if defined(CHIP_BEST1501P)
                if (pmu_ana_volt_is_high() == false)
                {
                    pmu_ntc_capture_start(NULL);
                }
                else
                {
                    BATTERY_TRACE(1, "%s stop ana check", __func__);
                }
#endif
                break;

            case APP_BATTERY_STATUS_CHARGING:
                app_battery_handle_process_charging((uint32_t)status, msg_prams);
                break;

            default:
                break;
        }

#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
        if (voltage_sample && app_battery_is_measurement_valid())
            ntt_low_bat_prompt_on_sample(status);
        else if (status == APP_BATTERY_STATUS_CHARGING)
            ntt_low_bat_prompt_service(true);
#endif
        if (app_battery_measure.currlevel <= 100)
        {
            app_ibrt_customif_cmd_sync_battery_level(app_battery_get_precise_percent());
        }
#ifdef IBRT
        /* Use the same rounded and filtered APP value as 0x32. The BLE
         * last-accepted cache suppresses unchanged values; a missed or
         * unavailable first notify can retry at the next valid ADC sample.
         * No new ADC or TWS periodic timer. */
        if (voltage_sample && app_battery_is_measurement_valid() &&
            app_ibrt_if_get_ui_role() == TWS_UI_MASTER)
        {
            sparrow_push_battery_level_notify(!bts_tws_if_is_tws_link_connected());
        }
#endif
    }

    if (NULL != app_battery_measure.user_cb)
    {
        uint8_t batteryLevel;

#ifdef __INTERCONNECTION__
        APP_BATTERY_INFO_T *pBatteryInfo;
        pBatteryInfo = (APP_BATTERY_INFO_T *)&app_battery_measure.currentBatteryInfo;
        pBatteryInfo->chargingStatus =
            ((app_battery_measure.status == APP_BATTERY_STATUS_CHARGING) ? 1 : 0);
        batteryLevel = pBatteryInfo->batteryLevel;
#else
        batteryLevel = app_battery_measure.currlevel;
#endif

        app_battery_measure.user_cb(app_battery_measure.currvolt,
                                    batteryLevel,
                                    app_battery_measure.status,
                                    status,
                                    msg_prams);
    }

    return 0;
}

int app_battery_register(APP_BATTERY_CB_T user_cb)
{
    if(NULL == app_battery_measure.user_cb)
    {
        app_battery_measure.user_cb = user_cb;
        return 0;
    }
    return 1;
}

int app_battery_get_info(APP_BATTERY_MV_T *currvolt, uint8_t *currlevel, enum APP_BATTERY_STATUS_T *status)
{
    if (currvolt)
    {
        *currvolt = app_battery_measure.currvolt;
    }

    if (currlevel)
    {
#ifdef __INTERCONNECTION__
        *currlevel = app_battery_measure.currentBatteryInfo;
#else
        *currlevel = app_battery_measure.currlevel;
#endif
    }

    if (status)
    {
        *status = app_battery_measure.status;
    }

    return 0;
}

#ifdef MORE_THAN_ONE_TYPE_OF_CHARGER
static void app_battery_gpadc_configuration_init(void)
{
    if (charger_package_type_get() == CHARGER_PACKAGE_TYPE_SIP_1620)
    {
        app_vbat_ch = HAL_GPADC_CHAN_BATTERY;
        app_vbat_volt_div = 4;
    }
}
#endif

int app_battery_open(void)
{
    BATTERY_TRACE(3,"%s batt range:%d~%d",__func__,APP_BATTERY_MIN_MV,APP_BATTERY_MAX_MV);
    int nRet = APP_BATTERY_OPEN_MODE_INVALID;

    /*
     * Battery ADC data is not valid yet.
     */
    g_battery_measure_valid = false;
    g_battery_last_valid_percent = 0xFF;

#ifdef MORE_THAN_ONE_TYPE_OF_CHARGER
    app_battery_gpadc_configuration_init();
#endif

    BATTERY_TRACE(0,"%s: app_vbat_ch=%d app_vbat_volt_div=%d",__func__,app_vbat_ch,app_vbat_volt_div);

    if (app_battery_timer == NULL)
    {
        app_battery_timer = osTimerCreate(osTimer(APP_BATTERY),osTimerPeriodic,NULL);
    }

    if (app_battery_pluginout_debounce_timer == NULL)
    {
        app_battery_pluginout_debounce_timer = osTimerCreate(osTimer(APP_BATTERY_PLUGINOUT_DEBOUNCE),osTimerOnce,&app_battery_pluginout_debounce_ctx);
    }

    app_battery_measure.status = APP_BATTERY_STATUS_NORMAL;

#ifdef __INTERCONNECTION__
    app_battery_measure.currentBatteryInfo = APP_BATTERY_DEFAULT_INFO;
    app_battery_measure.lastBatteryInfo = APP_BATTERY_DEFAULT_INFO;
    app_battery_measure.isMobileSupportSelfDefinedCommand = 0;
#else
    app_battery_measure.currlevel = APP_BATTERY_LEVEL_MAX;
#endif

    app_battery_measure.currvolt = APP_BATTERY_MAX_MV;
    app_battery_measure.lowvolt = APP_BATTERY_MIN_MV;
    app_battery_measure.highvolt = APP_BATTERY_MAX_MV;
    app_battery_measure.pdvolt = APP_BATTERY_PD_MV;
    app_battery_measure.chargetimeout = APP_BATTERY_CHARGE_TIMEOUT_MIN;
    app_battery_measure.periodic = APP_BATTERY_MEASURE_PERIODIC_QTY;
    app_battery_measure.cb = app_battery_event_process;
    app_battery_measure.user_cb = NULL;

    app_battery_measure.charger_status.prevolt = 0;
    app_battery_measure.charger_status.slope_1000_index = 0;
    app_battery_measure.charger_status.cnt = 0;

    /*
     * ------------------------------------------------------------
     * NTT BOOT DEBUG #1
     *
     * These are still initialization/default values.
     * ADC is not valid yet.
     * ------------------------------------------------------------
     */
    BATTERY_TRACE(3,"[BAT_BOOT] status=%d volt=%d level=%d",app_battery_measure.status,app_battery_measure.currvolt,app_battery_measure.currlevel);

    app_set_threadhandle(APP_MODULE_BATTERY,app_battery_handle_process);

    if (app_battery_ext_charger_detecter_cfg.pin != HAL_IOMUX_PIN_NUM)
    {
        hal_iomux_init((struct HAL_IOMUX_PIN_FUNCTION_MAP *)&app_battery_ext_charger_detecter_cfg,1);
        hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin,HAL_GPIO_DIR_IN,1);
    }

#ifndef BESUI_TWS_EN
    if (app_battery_ext_charger_enable_cfg.pin != HAL_IOMUX_PIN_NUM)
    {
        hal_iomux_init((struct HAL_IOMUX_PIN_FUNCTION_MAP *)&app_battery_ext_charger_detecter_cfg,1);
        hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin,HAL_GPIO_DIR_OUT,1);
    }
#endif

    /*
     * ------------------------------------------------------------
     * NTT BOOT DEBUG #2
     *
     * Read charger indication ONCE.
     *
     * Important:
     * Do not call app_battery_charger_indication_open()
     * several times only for debug purposes.
     * ------------------------------------------------------------
     */
    enum APP_BATTERY_CHARGER_T boot_charger_status = (enum APP_BATTERY_CHARGER_T)app_battery_charger_indication_open();

    /*
     * Read ICP1205 electrical status at the same timing.
     */
    uint8_t boot_chrg_sts2 = icp1205_get_chrg_sts2();

    BATTERY_TRACE(4,"[BAT_BOOT_DETECT] charger=%d STS2=0x%02X status=%d valid=%d",
        boot_charger_status,
        boot_chrg_sts2,
        app_battery_measure.status,
        g_battery_measure_valid);

    /*
     * ------------------------------------------------------------
     * CHARGER PLUGIN
     * ------------------------------------------------------------
     */
    if (boot_charger_status == APP_BATTERY_CHARGER_PLUGIN)
    {
        app_battery_measure.status = APP_BATTERY_STATUS_CHARGING;
        app_battery_measure.start_time = hal_sys_timer_get();

#ifndef BESUI_TWS_EN
        if (app_battery_ext_charger_enable_cfg.pin != HAL_IOMUX_PIN_NUM)
        {
            hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin,HAL_GPIO_DIR_OUT,0);
        }
#endif

        BATTERY_TRACE(4,"[BAT_BOOT_CHG] charger=%d status=%d STS2=0x%02X volt=%d level=%d",
            boot_charger_status,
            app_battery_measure.status,
            boot_chrg_sts2,
            app_battery_measure.currvolt,
            app_battery_measure.currlevel);

#if (CHARGER_PLUGINOUT_RESET == 0)
        nRet = APP_BATTERY_OPEN_MODE_CHARGING_PWRON;
#else
        nRet = APP_BATTERY_OPEN_MODE_CHARGING;
#endif
    }
    else
    {
        /*
         * --------------------------------------------------------
         * NORMAL / CHARGER PLUGOUT
         * --------------------------------------------------------
         */
        app_battery_measure.status = APP_BATTERY_STATUS_NORMAL;

        nRet = APP_BATTERY_OPEN_MODE_NORMAL;

        BATTERY_TRACE(4,"[BAT_BOOT_NORMAL] charger=%d status=%d STS2=0x%02X volt=%d level=%d",
            boot_charger_status,
            app_battery_measure.status,
            boot_chrg_sts2,
            app_battery_measure.currvolt,
            app_battery_measure.currlevel);
    }

    /*
     * ------------------------------------------------------------
     * NTT BOOT DEBUG #3
     *
     * Final app_battery_open() classification.
     *
     * nRet:
     *   NORMAL
     *   CHARGING
     *   CHARGING_PWRON
     * ------------------------------------------------------------
     */
    BATTERY_TRACE(4,"[BAT_BOOT_RESULT] ret=%d charger=%d status=%d STS2=0x%02X",
        nRet,
        boot_charger_status,
        app_battery_measure.status,
        boot_chrg_sts2);

    return nRet;
}

int app_battery_start(void)
{
    BATTERY_TRACE(2,"%s %d",__func__, APP_BATTERY_MEASURE_PERIODIC_FAST_MS);

#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
    ntt_low_bat_enabled = true;
#endif
    app_battery_timer_start(APP_BATTERY_MEASURE_PERIODIC_FAST);

    return 0;
}

int app_battery_stop(void)
{
#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
    ntt_low_bat_enabled = false;
    ntt_low_bat_tx_valid = false;
    ntt_low_bat_timer_stop();
#endif
    osTimerStop(app_battery_timer);

    return 0;
}

int app_battery_close(void)
{
#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
    ntt_low_bat_enabled = false;
    ntt_low_bat_timer_stop();
    ntt_low_bat_local_known = false;
    ntt_low_bat_peer_known = false;
    ntt_low_bat_tx_valid = false;
    ntt_low_bat_role_known = false;
    ntt_low_bat_role_guard = false;
    ntt_low_bat_armed = false;
#endif
    hal_gpadc_close(HAL_GPADC_CHAN_BATTERY);

    return 0;
}


static int32_t app_battery_charger_slope_calc(int32_t t1, int32_t v1, int32_t t2, int32_t v2)
{
    int32_t slope_1000;
    slope_1000 = (v2-v1)*1000/(t2-t1);
    return slope_1000;
}

static int app_battery_charger_handle_process(void)
{
    int nRet = 1;
    int8_t i=0,cnt=0;
    uint32_t slope_1000 = 0;
    uint32_t charging_min;
    static uint8_t overvolt_full_charge_cnt = 0;
    static uint8_t ext_pin_full_charge_cnt = 0;

    charging_min = hal_sys_timer_get() - app_battery_measure.start_time;
    charging_min = TICKS_TO_MS(charging_min)/1000/60;
    if (charging_min >= app_battery_measure.chargetimeout)
    {
        // BATTERY_TRACE(0,"TIMEROUT-->FULL_CHARGING");
        nRet = -1;
        goto exit;
    }

    if ((app_battery_measure.charger_status.cnt++%APP_BATTERY_CHARGING_OVERVOLT_MEASURE_CNT) == 0)
    {
        if (app_battery_measure.currvolt>=(app_battery_measure.highvolt+APP_BATTERY_CHARGE_OFFSET_MV))
        {
            overvolt_full_charge_cnt++;
        }
        else
        {
            overvolt_full_charge_cnt = 0;
        }
        if (overvolt_full_charge_cnt>=APP_BATTERY_CHARGING_OVERVOLT_DEDOUNCE_CNT)
        {
            //BATTERY_TRACE(0,"OVERVOLT-->FULL_CHARGING");
            nRet = -1;
            goto exit;
        }
    }

    if ((app_battery_measure.charger_status.cnt++%APP_BATTERY_CHARGING_EXTPIN_MEASURE_CNT) == 0)
    {
        if (app_battery_ext_charger_detecter_cfg.pin != HAL_IOMUX_PIN_NUM)
        {
            if (hal_gpio_pin_get_val((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin))
            {
                ext_pin_full_charge_cnt++;
            }
            else
            {
                ext_pin_full_charge_cnt = 0;
            }
            if (ext_pin_full_charge_cnt>=APP_BATTERY_CHARGING_EXTPIN_DEDOUNCE_CNT)
            {
                BATTERY_TRACE(0,"EXT PIN-->FULL_CHARGING");
                nRet = -1;
                goto exit;
            }
        }
    }

    if ((app_battery_measure.charger_status.cnt++%APP_BATTERY_CHARGING_SLOPE_MEASURE_CNT) == 0)
    {
        if (!app_battery_measure.charger_status.prevolt)
        {
            app_battery_measure.charger_status.slope_1000[app_battery_measure.charger_status.slope_1000_index%APP_BATTERY_CHARGING_SLOPE_TABLE_COUNT] = slope_1000;
            app_battery_measure.charger_status.prevolt = app_battery_measure.currvolt;
            for (i=0; i<APP_BATTERY_CHARGING_SLOPE_TABLE_COUNT; i++)
            {
                app_battery_measure.charger_status.slope_1000[i]=100;
            }
        }
        else
        {
            slope_1000 = app_battery_charger_slope_calc(0, app_battery_measure.charger_status.prevolt,
                         APP_BATTERY_CHARGING_PERIODIC_MS*APP_BATTERY_CHARGING_SLOPE_MEASURE_CNT/1000, app_battery_measure.currvolt);
            app_battery_measure.charger_status.slope_1000[app_battery_measure.charger_status.slope_1000_index%APP_BATTERY_CHARGING_SLOPE_TABLE_COUNT] = slope_1000;
            app_battery_measure.charger_status.prevolt = app_battery_measure.currvolt;
            for (i=0; i<APP_BATTERY_CHARGING_SLOPE_TABLE_COUNT; i++)
            {
                if (app_battery_measure.charger_status.slope_1000[i]>0)
                    cnt++;
                else
                    cnt--;
                BATTERY_TRACE(3,"slope_1000[%d]=%d cnt:%d", i,app_battery_measure.charger_status.slope_1000[i], cnt);
            }
            BATTERY_TRACE(3,"app_battery_charger_slope_proc slope*1000=%d cnt:%d nRet:%d", slope_1000, cnt, nRet);
            if (cnt>1)
            {
                nRet = 1;
            }/*else (3>=cnt && cnt>=-3){
                nRet = 0;
            }*/else
            {
                if (app_battery_measure.currvolt>=(app_battery_measure.highvolt-APP_BATTERY_CHARGE_OFFSET_MV))
                {
                    BATTERY_TRACE(0,"SLOPE-->FULL_CHARGING");
                    nRet = -1;
                }
            }
        }
        app_battery_measure.charger_status.slope_1000_index++;
    }
exit:
    g_battery_full_charged = (nRet == -1);
    return nRet;
}

static enum APP_BATTERY_CHARGER_T app_battery_charger_forcegetstatus(void)
{
    enum APP_BATTERY_CHARGER_T status = APP_BATTERY_CHARGER_QTY;
    enum PMU_CHARGER_STATUS_T charger;

    charger = pmu_charger_get_status();

    if (charger == PMU_CHARGER_PLUGIN)
    {
        status = APP_BATTERY_CHARGER_PLUGIN;
        // BATTERY_TRACE(0,"force APP_BATTERY_CHARGER_PLUGIN");
    }
    else
    {
        status = APP_BATTERY_CHARGER_PLUGOUT;
        // BATTERY_TRACE(0,"force APP_BATTERY_CHARGER_PLUGOUT");
    }

    return status;
}

static void app_battery_charger_handler(enum PMU_CHARGER_STATUS_T status)
{
    BATTERY_TRACE(2,"%s: status=%d", __func__, status);
    pmu_charger_set_irq_handler(NULL);
    app_battery_event_process(APP_BATTERY_STATUS_PLUGINOUT,
                              (status == PMU_CHARGER_PLUGIN) ? APP_BATTERY_CHARGER_PLUGIN : APP_BATTERY_CHARGER_PLUGOUT);
#ifdef BESUI_1WIRE_EN
    communication_uart_function_enable(true);
#endif
}

static void app_battery_pluginout_debounce_start(void)
{
    BATTERY_TRACE(1,"%s", __func__);
#if defined(BT_USB_AUDIO_DUAL_MODE)
    btusb_switch(BTUSB_MODE_BT);
#endif
    app_battery_pluginout_debounce_ctx = (uint32_t)app_battery_charger_forcegetstatus();
    app_battery_pluginout_debounce_cnt = 1;
    osTimerStart(app_battery_pluginout_debounce_timer, CHARGER_PLUGINOUT_DEBOUNCE_MS);
}

static void app_battery_pluginout_debounce_handler(void const *param)
{
    enum APP_BATTERY_CHARGER_T status_charger = app_battery_charger_forcegetstatus();

#ifdef BESUI_TWS_EN
    bool factory_flag = false;
#endif

    (void)param;

    if (app_battery_pluginout_debounce_ctx == (uint32_t)status_charger)
    {
        app_battery_pluginout_debounce_cnt++;
    }
    else
    {
        BATTERY_TRACE(2,"%s dithering cnt %u",__func__,app_battery_pluginout_debounce_cnt);

        /*
         * 新狀態這次已經讀到一次，
         * 所以建議從 1 開始。
         */
        app_battery_pluginout_debounce_cnt = 1;
        app_battery_pluginout_debounce_ctx = (uint32_t)status_charger;
    }

#ifdef BESUI_TWS_EN
    BATTERY_TRACE(2,"[UIBAT]%s cnt=%u",__func__,app_battery_pluginout_debounce_cnt);

#ifdef BESUI_1WIRE_EN
    if (status_charger == APP_BATTERY_CHARGER_PLUGOUT)
    {
        communication_uart_function_enable(true);
    }
#endif
#endif

    BATTERY_TRACE(3,
                "[CHG_DEBOUNCE] sample=%u cnt=%u ctx=%u",
                status_charger,
                app_battery_pluginout_debounce_cnt,
                app_battery_pluginout_debounce_ctx);

    BATTERY_TRACE(0,"[CHG_DEBOUNCE] app_battery_pluginout_debounce_cnt =%d",app_battery_pluginout_debounce_cnt);

    if (app_battery_pluginout_debounce_cnt >= CHARGER_PLUGINOUT_DEBOUNCE_CNT)
    {
        BATTERY_TRACE(2,"%s %s",__func__,status_charger == APP_BATTERY_CHARGER_PLUGOUT ?"PLUGOUT" :"PLUGIN");
        /*
         * ==================================================
         * NTT 左右耳 Case State 同步入口
         * 必須放在 debounce 穩定確認之後。
         * ==================================================
         */
        BATTERY_TRACE(2,"[NTT_CASE_BRIDGE] current=%d last=%d",status_charger,g_ntt_last_case_state);
#ifdef IBRT
        if (status_charger == APP_BATTERY_CHARGER_PLUGIN)
            ntt_app_battery_local_case_confirm(true);
#endif
        if (status_charger != g_ntt_last_case_state)
        {
            BATTERY_TRACE(2,"[NTT_CASE_BRIDGE] state changed %d -> %d",g_ntt_last_case_state,status_charger);
            g_ntt_last_case_state = status_charger;
            if (status_charger == APP_BATTERY_CHARGER_PLUGIN)
            {
                BATTERY_TRACE(0,"[NTT_CASE_HW] confirmed PLUGIN -> IN_CASE");
                ntt_case_state_sync_local_update(true);
                //app_key_handle_pause_music_on_pogo_in();
            }
            else if (status_charger == APP_BATTERY_CHARGER_PLUGOUT)
            {
                BATTERY_TRACE(0,"[NTT_CASE_HW] PMU PLUGOUT ignored; wait UART idle");
                //BATTERY_TRACE(0,"[NTT_CASE_HW] confirmed PLUGOUT -> OUT_CASE");
                //ntt_case_state_sync_local_update(false);
            }
        }
        else
        {
            BATTERY_TRACE(2,"[NTT_CASE_BRIDGE] duplicate ignored state=%d",status_charger);
        }

        /*
         * ==================================================
         * 原本 PLUGIN / PLUGOUT 處理流程
         * ==================================================
         */
        if (status_charger == APP_BATTERY_CHARGER_PLUGIN)
        {
            /*
             * Pogo pin confirmed inserted.
             * Pause music if A2DP is streaming.
             */
            //app_key_handle_pause_music_on_pogo_in();

#ifndef BESUI_TWS_EN
            if (app_battery_ext_charger_enable_cfg.pin != HAL_IOMUX_PIN_NUM)
            {
                hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_enable_cfg.pin,HAL_GPIO_DIR_OUT,0);
            }
#endif

#ifdef BESUI_TWS_EN
            factory_flag = app_charge_fast_exit_factory_mode();

            if (factory_flag)
            {
                pmu_charger_set_irq_handler(app_battery_charger_handler);
                osTimerStop(app_battery_pluginout_debounce_timer);
                return;
            }
#endif

#ifdef BESUI_CHARGE_EN
            if (!besui_bat_charge_sta_get())
            {
                BATTERY_TRACE(0,"close box charging");
                besui_bat_charge_sta_set(true);
                if (uicom.poweron_bat_det_flag)
                {
                    app_charge_putinout_ui_post_msg(CHARGE_PLUGIN);
                }
            }
#endif

            app_battery_measure.start_time = hal_sys_timer_get();

#ifdef BESUI_STEREO_EN
            if ((!app_ui_charging_io_read((enum HAL_GPIO_PIN_T)HAL_IOMUX_PIN_P1_7)) && app_get_charging_status())
            {
                BATTERY_TRACE(0,"close box charging -2");
                app_shutdown();
            }
#endif
        }
        else
        {
#ifdef BESUI_TWS_EN
            besui_bat_full_sta_set(false);
#else
            if (app_battery_ext_charger_enable_cfg.pin != HAL_IOMUX_PIN_NUM)
            {
                hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_enable_cfg.pin,HAL_GPIO_DIR_OUT,1);
            }
#endif

#ifdef BESUI_CHARGE_EN
#ifdef BESUI_NTC_EN
            if (!ntc_charger_status())
#endif
            {
                if (besui_bat_charge_sta_get())
                {
                    BATTERY_TRACE(0,"charging open box");
                    besui_bat_charge_sta_set(false);
                    if (uicom.poweron_bat_det_flag)
                    {
                        app_charge_putinout_ui_post_msg(CHARGE_PLUGOUT);
                    }
                }
            }
#endif
        }

        app_battery_event_process(APP_BATTERY_STATUS_CHARGING,status_charger);
        pmu_charger_set_irq_handler(app_battery_charger_handler);
        osTimerStop(app_battery_pluginout_debounce_timer);
    }
    else
    {
        osTimerStart(app_battery_pluginout_debounce_timer,CHARGER_PLUGINOUT_DEBOUNCE_MS);
    }
}

int app_battery_charger_indication_open(void)
{
    enum APP_BATTERY_CHARGER_T status = APP_BATTERY_CHARGER_QTY;
    uint8_t cnt = 0;

    BATTERY_TRACE(1,"%s",__func__);

    pmu_charger_init();

    do
    {
        status = app_battery_charger_forcegetstatus();
        if (status == APP_BATTERY_CHARGER_PLUGIN)
            break;
        osDelay(20);
    }
    while(cnt++<5);

#ifndef BESUI_TWS_EN
    if (app_battery_ext_charger_detecter_cfg.pin != HAL_IOMUX_PIN_NUM)
    {
        if (!hal_gpio_pin_get_val((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin))
        {
            status = APP_BATTERY_CHARGER_PLUGIN;
        }
    }
#endif

    pmu_charger_set_irq_handler(app_battery_charger_handler);

    return status;
}

int8_t app_battery_current_level(void)
{
#ifdef __INTERCONNECTION__
    return app_battery_measure.currentBatteryInfo & 0x7f;
#else
    return app_battery_measure.currlevel;
#endif
}

int8_t app_battery_is_charging(void)
{
    return (APP_BATTERY_STATUS_CHARGING == app_battery_measure.status);
}
typedef uint16_t NTP_VOLTAGE_MV_T;
typedef uint16_t NTP_TEMPERATURE_C_T;

#define NTC_CAPTURE_STABLE_COUNT (5)
#define NTC_CAPTURE_TEMPERATURE_STEP (4)
#define NTC_CAPTURE_TEMPERATURE_REF (15)
#define NTC_CAPTURE_VOLTAGE_REF (1100)

typedef void (*NTC_CAPTURE_MEASURE_CB_T)(NTP_TEMPERATURE_C_T);

struct NTC_CAPTURE_MEASURE_T
{
    NTP_TEMPERATURE_C_T temperature;
    NTP_VOLTAGE_MV_T currvolt;
    NTP_VOLTAGE_MV_T voltage[NTC_CAPTURE_STABLE_COUNT];
    uint16_t index;
    NTC_CAPTURE_MEASURE_CB_T cb;
};

static struct NTC_CAPTURE_MEASURE_T ntc_capture_measure;

void ntc_capture_irqhandler(uint16_t irq_val, HAL_GPADC_MV_T volt)
{
    uint32_t meanVolt = 0;
    //BATTERY_TRACE(3,"%s %d irq:0x%04x",__func__, volt, irq_val);

    if (volt == HAL_GPADC_BAD_VALUE)
    {
        return;
    }

    ntc_capture_measure.voltage[ntc_capture_measure.index++%NTC_CAPTURE_STABLE_COUNT] = volt;

    if (ntc_capture_measure.index > NTC_CAPTURE_STABLE_COUNT)
    {
        for (uint8_t i=0; i<NTC_CAPTURE_STABLE_COUNT; i++)
        {
            meanVolt += ntc_capture_measure.voltage[i];
        }
        meanVolt /= NTC_CAPTURE_STABLE_COUNT;
        ntc_capture_measure.currvolt = meanVolt;
    }
    else if (!ntc_capture_measure.currvolt)
    {
        ntc_capture_measure.currvolt = volt;
    }
    ntc_capture_measure.temperature = ((int32_t)ntc_capture_measure.currvolt - NTC_CAPTURE_VOLTAGE_REF)/NTC_CAPTURE_TEMPERATURE_STEP + NTC_CAPTURE_TEMPERATURE_REF;
    pmu_ntc_capture_disable();
    //BATTERY_TRACE(3,"%s ad:%d temperature:%d",__func__, ntc_capture_measure.currvolt, ntc_capture_measure.temperature);
#ifdef BESUI_NTC_EN
    app_ntc_detect_process(volt);
#endif
    aw_ntc_detect_process(volt);
}


int ntc_capture_open(void)
{

    ntc_capture_measure.currvolt = 0;
    ntc_capture_measure.index = 0;
    ntc_capture_measure.temperature = 0;
    ntc_capture_measure.cb = NULL;

    pmu_ntc_capture_enable();
    hal_gpadc_open(HAL_GPADC_CHAN_0, HAL_GPADC_ATP_ONESHOT, ntc_capture_irqhandler);
    return 0;
}

int ntc_capture_start(void)
{
    pmu_ntc_capture_enable();
    hal_gpadc_open(HAL_GPADC_CHAN_0, HAL_GPADC_ATP_ONESHOT, ntc_capture_irqhandler);
    return 0;
}
#else

#define IS_USE_SOC_PMU_PLUGINOUT

#ifdef IS_USE_SOC_PMU_PLUGINOUT

#ifndef CHARGER_PLUGINOUT_DEBOUNCE_MS
#define CHARGER_PLUGINOUT_DEBOUNCE_MS (50)
#endif

#ifndef CHARGER_PLUGINOUT_DEBOUNCE_CNT
#define CHARGER_PLUGINOUT_DEBOUNCE_CNT (3)
#endif

static void app_battery_pluginout_debounce_start(void);
static void app_battery_pluginout_debounce_handler(void const *param);
osTimerDef (APP_BATTERY_PLUGINOUT_DEBOUNCE, app_battery_pluginout_debounce_handler);
static osTimerId app_battery_pluginout_debounce_timer = NULL;
static uint32_t app_battery_pluginout_debounce_ctx = 0;
static uint32_t app_battery_pluginout_debounce_cnt = 0;

static int app_battery_handle_process(APP_MESSAGE_BODY *msg_body)
{
    uint8_t status;

    APP_BATTERY_GET_STATUS(msg_body->message_id, status);

    if (status == APP_BATTERY_STATUS_PLUGINOUT){
        app_battery_pluginout_debounce_start();
    }

    return 0;
}

static void app_battery_event_process(enum APP_BATTERY_STATUS_T status, APP_BATTERY_MV_T volt)
{
    uint32_t app_battevt;
    APP_MESSAGE_BLOCK msg;

    BATTERY_TRACE(3,"%s %d,%d",__func__, status, volt);
    msg.mod_id = APP_MODULE_BATTERY;
#if defined(USE_BASIC_THREADS)
    msg.mod_level = APP_MOD_LEVEL_0;
#endif
    APP_BATTERY_SET_MESSAGE(app_battevt, status, volt);
    msg.msg_body.message_id = app_battevt;
    msg.msg_body.message_ptr = (uint32_t)NULL;
    app_mailbox_put(&msg);
}

static void app_battery_charger_handler(enum PMU_CHARGER_STATUS_T status)
{
    BATTERY_TRACE(2,"%s: status=%d", __func__, status);
    pmu_charger_set_irq_handler(NULL);
    app_battery_event_process(APP_BATTERY_STATUS_PLUGINOUT,
                              (status == PMU_CHARGER_PLUGIN) ? APP_BATTERY_CHARGER_PLUGIN : APP_BATTERY_CHARGER_PLUGOUT);
}

static enum APP_BATTERY_CHARGER_T app_battery_charger_forcegetstatus(void)
{
    enum APP_BATTERY_CHARGER_T status = APP_BATTERY_CHARGER_QTY;
    enum PMU_CHARGER_STATUS_T charger;

    charger = pmu_charger_get_status();

    if (charger == PMU_CHARGER_PLUGIN)
    {
        status = APP_BATTERY_CHARGER_PLUGIN;
    }
    else
    {
        status = APP_BATTERY_CHARGER_PLUGOUT;
    }

    return status;
}

static void app_battery_pluginout_debounce_start(void)
{
    BATTERY_TRACE(1,"%s", __func__);

    app_battery_pluginout_debounce_ctx = (uint32_t)app_battery_charger_forcegetstatus();
    app_battery_pluginout_debounce_cnt = 1;
    osTimerStart(app_battery_pluginout_debounce_timer, CHARGER_PLUGINOUT_DEBOUNCE_MS);
}

static void app_battery_pluginout_event_callback(enum APP_BATTERY_CHARGER_T event);

static void app_battery_pluginout_debounce_handler(void const *param)
{
    enum APP_BATTERY_CHARGER_T status_charger = app_battery_charger_forcegetstatus();

	BATTERY_TRACE(1,"@@@app_battery_pluginout_debounce_handler");
	
#ifdef BESUI_TWS_EN
    bool factory_flag = false;
#endif
    if(app_battery_pluginout_debounce_ctx == (uint32_t) status_charger){
        app_battery_pluginout_debounce_cnt++;
    }
    else
    {
        BATTERY_TRACE(2,"%s dithering cnt %u", __func__, app_battery_pluginout_debounce_cnt);
        app_battery_pluginout_debounce_cnt = 0;
        app_battery_pluginout_debounce_ctx = (uint32_t)status_charger;
    }
#ifdef BESUI_TWS_EN
    BATTERY_TRACE(1, "[UIBAT]%s cnt %d", __func__, app_battery_pluginout_debounce_cnt);
#ifdef BESUI_1WIRE_EN
    if(status_charger == APP_BATTERY_CHARGER_PLUGOUT)
    {
        communication_uart_function_enable(true);
    }
#endif
#endif
    if (app_battery_pluginout_debounce_cnt >= CHARGER_PLUGINOUT_DEBOUNCE_CNT){
        BATTERY_TRACE(2,"%s %s", __func__, status_charger == APP_BATTERY_CHARGER_PLUGOUT ? "PLUGOUT" : "PLUGIN");
        if (status_charger == APP_BATTERY_CHARGER_PLUGIN)
        {
#ifndef BESUI_TWS_EN
            if (app_battery_ext_charger_enable_cfg.pin != HAL_IOMUX_PIN_NUM)
            {
                hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin, HAL_GPIO_DIR_OUT, 0);
            }
#endif           
#ifdef BESUI_TWS_EN
            factory_flag = app_charge_fast_exit_factory_mode();

            if(factory_flag)
            {
                return;
            }
#endif
#ifdef BESUI_CHARGE_EN
            if(!besui_bat_charge_sta_get())
            {
                BATTERY_TRACE(0,"close box charging");
                besui_bat_charge_sta_set(true);

                if(uicom.poweron_bat_det_flag)
                {
                    app_charge_putinout_ui_post_msg(CHARGE_PLUGIN);
                }
            }
#endif
            app_battery_measure.start_time = hal_sys_timer_get();
        }
        else
        {
#ifdef BESUI_TWS_EN
            besui_bat_full_sta_set(false);
#else
            if (app_battery_ext_charger_enable_cfg.pin != HAL_IOMUX_PIN_NUM)
            {
                hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin, HAL_GPIO_DIR_OUT, 1);
            }
#endif
#ifdef BESUI_CHARGE_EN
            {
                if(besui_bat_charge_sta_get())
                {
                    BATTERY_TRACE(0,"charging open box");
                    besui_bat_charge_sta_set(false);
                    if(uicom.poweron_bat_det_flag)
                    {
                        app_charge_putinout_ui_post_msg(CHARGE_PLUGOUT);
                    }
                }
            }
#endif
        }
        app_battery_pluginout_event_callback(status_charger);
        pmu_charger_set_irq_handler(app_battery_charger_handler);
        osTimerStop(app_battery_pluginout_debounce_timer);
    }else{
        osTimerStart(app_battery_pluginout_debounce_timer, CHARGER_PLUGINOUT_DEBOUNCE_MS);
    }
}

int app_battery_charger_indication_open(void)
{
    enum APP_BATTERY_CHARGER_T status = APP_BATTERY_CHARGER_QTY;

    BATTERY_TRACE(1,"%s",__func__);

    pmu_charger_init();

    pmu_charger_set_irq_handler(app_battery_charger_handler);

    return status;
}
#endif

int app_battery_open(void)
{
    app_battery_opened_callback();
#ifdef IS_USE_SOC_PMU_PLUGINOUT
    if (app_battery_pluginout_debounce_timer == NULL)
    {
        app_battery_pluginout_debounce_timer =
            osTimerCreate (osTimer(APP_BATTERY_PLUGINOUT_DEBOUNCE),
            osTimerOnce, &app_battery_pluginout_debounce_ctx);
    }

    app_set_threadhandle(APP_MODULE_BATTERY, app_battery_handle_process);

    app_battery_charger_indication_open();

    if (pmu_ntt_case_closed_latch_get())
    {
        ntt_case_state_sync_local_update(true);
    }
#endif

    // initialize the custom battery manager here
    // returned value could be:
    // #define APP_BATTERY_OPEN_MODE_INVALID        (-1)
    // #define APP_BATTERY_OPEN_MODE_NORMAL         (0)
    // #define APP_BATTERY_OPEN_MODE_CHARGING       (1)
    // #define APP_BATTERY_OPEN_MODE_CHARGING_PWRON (2)
    return APP_BATTERY_OPEN_MODE_NORMAL;
}

int app_battery_start(void)
{
    // start battery measurement timer here
    return 0;
}

int app_battery_stop(void)
{
    // stop battery measurement timer here
    return 0;
}

int app_battery_get_info(APP_BATTERY_MV_T *currvolt, uint8_t *currlevel, enum APP_BATTERY_STATUS_T *status)
{
    // should just return battery level via currlevel for hfp battery level indication
    *currlevel = APP_BATTERY_LEVEL_MAX;
    return 0;
}

#ifdef IS_USE_SOC_PMU_PLUGINOUT
static void app_battery_pluginout_event_callback(enum APP_BATTERY_CHARGER_T event)
{
    if (APP_BATTERY_CHARGER_PLUGOUT == event)
    {
        BATTERY_TRACE(0, "Charger plug out.");
    }
    else if (APP_BATTERY_CHARGER_PLUGIN == event)
    {
        BATTERY_TRACE(0, "Charger plug in.");
    }
}
#endif

int app_battery_register(APP_BATTERY_CB_T user_cb)
{
    // register the battery level update event callback
    return 0;
}

#endif

WEAK void app_battery_opened_callback(void)
{

}

#else
int app_battery_open(void)
{
    return 0;
}

int app_battery_start(void)
{
    return 0;
}
#endif
