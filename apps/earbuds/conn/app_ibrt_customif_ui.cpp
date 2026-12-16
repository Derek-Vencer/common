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
#include <string.h>
#include "apps.h"
#include "hal_trace.h"
#include "app_ibrt_internal.h"
#include "app_ibrt_customif_ui.h"
#include "bluetooth_bt_api.h"
#include "me_api.h"
#include "app_vendor_cmd_evt.h"
#include "besaud_api.h"
#include "app_battery.h"
#include "app_tws_ibrt_cmd_handler.h"
#include "bts_core_if.h"
#include "app_hfp.h"
#include "app_a2dp.h"
#include "app_bt_media_manager.h"
#include "app_dip.h"
#include "app_bt.h"
#include "audio_policy.h"
#include "app_ibrt_configure.h"
#include "app_ui_param_config.h"
#include "bts_module_if.h"
#if defined(IBRT_UI)
#include "app_ui_tws_fsm.h"
#endif
#include "dip_api.h"
#include "app_ibrt_debug.h"
#include "earbud_profiles_api.h"
#include "earbud_ux_api.h"
#ifdef MEDIA_PLAYER_SUPPORT
#include "app_media_player.h"
#endif
#include "ble_core_common.h"
#include "bes_gap_api.h"
#include "hfp_api.h"
#include "app_ibrt_customif_cmd.h"
#include "audio_cfg.h"

#if defined(SNDP_VAD_ENABLE)
#include "mcu_sensor_hub_app_soundplus.h"
#endif

#ifdef __BIXBY
#include "app_bixby_thirdparty_if.h"
#endif

#ifdef IBRT_UI
#include "app_ui_api.h"
#include "app_bt.h"

#ifdef GFPS_ENABLED
#include "gfps.h"
#endif

#ifdef __AI_VOICE__
#include "ai_spp.h"
#endif

#ifdef BESUI_APP_EN
#ifdef TOTA_v2
#include "app_tota_general.h"
#endif
#endif

#ifdef FINDMY_ENABLED
#include "findmy.h"
#endif

#if (BLE_AUDIO_ENABLED)
#include "bt_svc_lea_api.h"
#endif

#if defined(BESUI_TWS_EN) || defined(RSSI_SWITCH_ROLE_EN)
#include "besui_common.h"
#include "twsui_comm.h"
#endif
#ifdef BESUI_BTMSG_EN
#include "twsui_btmsg.h"
#endif
#if defined(BESUI_APP_EN) && defined(USER_TOTA_SPP_SYNC_KEY_EN)
#include "app_tota_conn.h"
#endif

extern void app_ibrt_customif_cmd_sync_battery_level(uint8_t current_level);
/* Explicit UART 0x07 open-case authorization; never inferred from IN_CASE. */
extern "C" bool ntt_case_open_reconnect_authorized(void);
extern "C" bool ntt_ota_mobile_reconnect_authorized(void);

/* Implemented by the Sparrow BLE service: proactive battery 0x31 Notify. */
extern void sparrow_push_battery_level_notify(bool slave_disconnected);

extern ibrt_link_status_changed_cb_t* ibrt_link_status_changed_client_cb;
extern ibrt_mgr_status_changed_cb_t *ibrt_mgr_status_changed_client_cb;
extern ibrt_ext_conn_policy_cb_t *ibrt_ext_conn_policy_client_cb;

uint32_t app_ibrt_customif_set_profile_delaytime_on_spp_connect(const uint8_t *uuid_data_ptr, uint8_t uuid_len);
extern void ntt_master_sync_all_user_settings_to_peer(void);
extern bool app_ui_user_role_switch(bool switch2master);
extern "C" void btif_hfp_ibrt_role_switch_handle(const bt_bdaddr_t *remote);
extern void ntt_tws_reconnect_after_mobile_profiles_ready_check(void);
extern uint8_t out_of_case_reconnect;
extern bool ntt_manual_pairing_mode;
#ifdef IBRT
static bool g_ntt_case_close_wait_poweroff = false;
/* Test24-C: independent in-case role handover state. */
#define NTT_INBOX_ROLE_RETRY_MS 200
#define NTT_INBOX_ROLE_MAX_RETRIES 10
static bool g_ntt_inbox_role_pending = false;
static uint8_t g_ntt_inbox_role_retry_count = 0;
static void ntt_inbox_role_retry_cb(void const *param);
osTimerDef(NTT_INBOX_ROLE_RETRY_TIMER, ntt_inbox_role_retry_cb);
static osTimerId g_ntt_inbox_role_retry_timer = NULL;
static void ntt_inbox_role_stop(void)
{
    if (g_ntt_inbox_role_retry_timer != NULL)
        osTimerStop(g_ntt_inbox_role_retry_timer);
    g_ntt_inbox_role_pending = false;
    g_ntt_inbox_role_retry_count = 0;
}
static void ntt_inbox_role_schedule_retry(void)
{
    if (g_ntt_inbox_role_retry_count >= NTT_INBOX_ROLE_MAX_RETRIES)
    {
        EARBUDS_TRACE(0, "[NTT_INBOX_ROLE][TEST24C] retry limit reached");
        return;
    }
    if (g_ntt_inbox_role_retry_timer == NULL)
        g_ntt_inbox_role_retry_timer = osTimerCreate(osTimer(NTT_INBOX_ROLE_RETRY_TIMER), osTimerOnce, NULL);
    if (g_ntt_inbox_role_retry_timer != NULL)
        osTimerStart(g_ntt_inbox_role_retry_timer, NTT_INBOX_ROLE_RETRY_MS);
    else
        EARBUDS_TRACE(0, "[NTT_INBOX_ROLE][TEST24C] retry timer unavailable");
}
static void ntt_inbox_role_retry_cb(void const *param)
{
    (void)param;
    if (ntt_case_state_get_local() != NTT_CASE_STATE_IN_CASE ||
        ntt_case_state_get_peer() != NTT_CASE_STATE_OUT_CASE ||
        !bts_tws_if_is_tws_link_connected() ||
        app_ibrt_if_get_ui_role() != TWS_UI_MASTER)
    {
        EARBUDS_TRACE(0, "[NTT_INBOX_ROLE][TEST24C] retry stopped: conditions changed");
        ntt_inbox_role_stop();
        return;
    }
    if (g_ntt_inbox_role_pending)
    {
        /* An accepted SDK request is not a rejection; never duplicate it. */
        EARBUDS_TRACE(0, "[NTT_INBOX_ROLE][TEST24C] accepted request still pending");
        return;
    }
    ++g_ntt_inbox_role_retry_count;
    EARBUDS_TRACE(1, "[NTT_INBOX_ROLE][TEST24C] retry=%u", g_ntt_inbox_role_retry_count);
    if (app_ui_user_role_switch(false))
    {
        g_ntt_inbox_role_pending = true;
        g_ntt_case_close_wait_poweroff = true;
        EARBUDS_TRACE(0, "[NTT_INBOX_ROLE][TEST24C] retry accepted");
    }
    else
    {
        EARBUDS_TRACE(0, "[NTT_INBOX_ROLE][TEST24C] retry rejected");
        ntt_inbox_role_schedule_retry();
    }
}
extern void earBudsCloseOff_PogonIn_StopTimer(void);
#endif
extern uint8_t out_of_case_reconnect;
static uint8_t g_device_id_need_resume_sco = BT_DEVICE_INVALID_ID;
extern bool ntt_user_manual_pairing_request;
extern bool ntt_first_no_mobile_pair_mode;
bool pairing_exited_on_out = false;
/* Test19: require a confirmed TWS pair and both CASE states. */
static bool g_ntt_pairing_case_blocked = true;
static bool g_ntt_pairing_open_seen = false;
static bool g_ntt_pairing_auto_pending = false;
extern "C" void ntt_auto_pairing_led_set(bool enabled);
extern "C" void ntt_pair_led_auto_report_fix9(void);
/*
 * Fix7: Missing Key may remove the last mobile record AFTER the
 * initial boot pairing decision. Preserve the current OPEN authorization
 * and retry only after both case states and the TWS link are ready.
 */
static void ntt_pairing_case_try_auto_start(void);
extern "C" void ntt_pairing_case_missing_key_deleted(void)
{
    if (!g_ntt_pairing_open_seen || g_ntt_pairing_case_blocked)
    {
        EARBUDS_TRACE(0,
            "[NTT_PAIR_CASE][FIX7] missing key deleted, no OPEN authorization");
        return;
    }

    g_ntt_pairing_auto_pending = true;
    EARBUDS_TRACE(0,
        "[NTT_PAIR_CASE][FIX7] missing key deleted, auto pairing pending");
    ntt_pairing_case_try_auto_start();
}

static void ntt_pairing_case_try_auto_start(void)
{
    if (!g_ntt_pairing_auto_pending || !g_ntt_pairing_open_seen ||
        g_ntt_pairing_case_blocked ||
        !bts_tws_if_is_tws_link_connected() ||
        app_ibrt_if_get_ui_role() != TWS_UI_MASTER ||
        ntt_case_state_get_local() != NTT_CASE_STATE_IN_CASE ||
        ntt_case_state_get_peer() != NTT_CASE_STATE_IN_CASE)
        return;
    EARBUDS_TRACE(5,
        "[NTT_PAIR_CASE] AUTO allow local=%d peer=%d tws=%d role=%d open=%d",
        ntt_case_state_get_local(), ntt_case_state_get_peer(),
        bts_tws_if_is_tws_link_connected(),
        app_ibrt_if_get_ui_role(), g_ntt_pairing_open_seen);
    g_ntt_pairing_auto_pending = false;
    EARBUDS_TRACE(0, "[NTT_PAIR_CASE][FIX7] pairing ready, report pair=2");
    ntt_first_no_mobile_pair_mode = true;
    ntt_manual_pairing_mode = true;
    ntt_user_manual_pairing_request = false;
    set_pair_status(0);
    enable_pair_status(1);
    set_er_discover_connectable_status(1);
    app_bt_set_access_mode(BTIF_BAM_GENERAL_ACCESSIBLE);
    ntt_auto_pairing_led_set(true);
    /* v0.9.41: immediately report pair=2, limited to a recent case 0x0F. */
    ntt_pair_led_auto_report_fix9();
    app_bt_reset_delay_power_off();
    EARBUDS_TRACE(0, "[NTT_PAIR_CASE] AUTO START both IN_CASE");
}
extern "C" void ntt_pairing_case_auto_request(void)
{
    g_ntt_pairing_auto_pending = true;
    EARBUDS_TRACE(0, "[NTT_PAIR_CASE] AUTO PENDING");
    ntt_pairing_case_try_auto_start();
}

/* Test20: allow one boot-only UART idle recheck while an authorized
 * automatic pairing request is waiting for both case states. */
extern "C" bool ntt_pairing_case_boot_uart_grace_allowed(void)
{
    return g_ntt_pairing_auto_pending && g_ntt_pairing_open_seen &&
           !g_ntt_pairing_case_blocked;
}

extern "C" bool ntt_pairing_both_in_case_allowed(void)
{
    return bts_tws_if_is_tws_link_connected() &&
           ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE &&
           ntt_case_state_get_peer() == NTT_CASE_STATE_IN_CASE;
}
extern "C" bool ntt_pairing_case_can_start(void)
{
    /*
     * Manual pairing is explicitly authorized by the charging case.
     * It does not require a preceding lid CLOSE/OPEN edge.
     * Both buds IN_CASE and TWS linked are mandatory for either path.
     */
    return ntt_pairing_both_in_case_allowed() &&
           (ntt_user_manual_pairing_request ||
            !g_ntt_pairing_case_blocked);
}
extern "C" void ntt_pairing_case_new_open(void)
{
    g_ntt_pairing_case_blocked = false;
    g_ntt_pairing_open_seen = true;
    EARBUDS_TRACE(0, "[NTT_PAIR_CASE] new open rearmed");
    ntt_pairing_case_try_auto_start();
}
extern "C" void ntt_pairing_case_stop(void)
{
    ntt_auto_pairing_led_set(false);
    g_ntt_pairing_case_blocked = true;
    g_ntt_pairing_open_seen = false;
    g_ntt_pairing_auto_pending = false;
    if (!app_ui_in_pairing_mode() && !get_er_discover_connectable_status() &&
        !ntt_manual_pairing_mode &&
        app_bt_get_curr_access_mode() != BTIF_BAM_GENERAL_ACCESSIBLE) return;
    EARBUDS_TRACE(0, "[NTT_PAIR_CASE] forced stop");
    ntt_manual_pairing_mode = false;
    ntt_user_manual_pairing_request = false;
    set_er_discover_connectable_status(0);
    enable_pair_status(0);
    if (app_ui_in_pairing_mode()) app_ui_exit_pairing_mode(false);
    app_bt_set_access_mode(BTIF_BAM_CONNECTABLE_ONLY);
}

extern "C" void app_bt_profile_connect_manager_opening_reconnect(void);
/*
 * Test4: retry mobile reconnect after fast-remove latch release.
 * The initial TWS-profiles reconnect may have been blocked by latch=1.
 */
extern "C" bool pmu_ntt_case_closed_latch_get(void);
static osTimerId s_ntt_fast_remove_reconnect_timer = NULL;
static uint8_t s_ntt_fast_remove_reconnect_attempts = 0;
static void ntt_fast_remove_reconnect_timer_cb(void const *arg);
osTimerDef(NTT_FAST_REMOVE_RECONNECT, ntt_fast_remove_reconnect_timer_cb);

static void ntt_fast_remove_reconnect_timer_cb(void const *arg)
{
    if (pmu_ntt_case_closed_latch_get() ||
        app_bt_ibrt_has_mobile_link_connected()) {
        EARBUDS_TRACE(0, "[NTT_FAST_REMOVE_RECON] stop latch/mobile");
        return;
    }

    if (bts_tws_if_is_tws_link_connected() &&
        app_ibrt_if_get_ui_role() == TWS_UI_SLAVE) {
        EARBUDS_TRACE(0, "[NTT_FAST_REMOVE_RECON] SLAVE skip mobile reconnect");
        return;
    }

    if (bts_tws_if_is_tws_link_connected() &&
        app_ibrt_if_get_ui_role() == TWS_UI_MASTER) {
        EARBUDS_TRACE(0, "[NTT_FAST_REMOVE_RECON] MASTER retry mobile");
    app_bt_profile_connect_manager_opening_reconnect();
        return;
    }

    if (++s_ntt_fast_remove_reconnect_attempts < 10 &&
        s_ntt_fast_remove_reconnect_timer != NULL) {
        osTimerStart(s_ntt_fast_remove_reconnect_timer, 300);
    } else {
        EARBUDS_TRACE(0, "[NTT_FAST_REMOVE_RECON] timeout");
    }
}

extern "C" void ntt_case_state_sync_local_update(bool in_case);
extern void set_er_inbox_status(uint8_t status);

/* Test25-B: Fast Remove is an inferred OUT_CASE event, not UART 0x07. */
extern "C" void ntt_fast_remove_case_out_update(void)
{
    if (pmu_ntt_case_closed_latch_get()) {
        EARBUDS_TRACE(0, "[NTT_FAST_REMOVE_CASE][TEST25B] skip: latch=1");
        return;
    }
    set_er_inbox_status(0);
    ntt_case_state_sync_local_update(false);
    app_ui_set_local_box_state(IBRT_OUT_BOX);
    app_ui_sync_box_state(IBRT_OUT_BOX);
    EARBUDS_TRACE(0, "[NTT_FAST_REMOVE_CASE][TEST25B] OUT_CASE synced, UART07 unchanged");
}

extern "C" void ntt_fast_remove_mobile_reconnect_request(void)
{
    if (s_ntt_fast_remove_reconnect_timer == NULL) {
        s_ntt_fast_remove_reconnect_timer =
            osTimerCreate(osTimer(NTT_FAST_REMOVE_RECONNECT), osTimerOnce, NULL);
    }
    if (s_ntt_fast_remove_reconnect_timer != NULL) {
        s_ntt_fast_remove_reconnect_attempts = 0;
        osTimerStop(s_ntt_fast_remove_reconnect_timer);
        osTimerStart(s_ntt_fast_remove_reconnect_timer, 300);
        EARBUDS_TRACE(0, "[NTT_FAST_REMOVE_RECON] scheduled");
    }
}


/*
 * Implemented in apps/btapp/bt_app/app_keyhandle.cpp
 */
extern void app_key_handle_pause_music_on_pogo_in(void);
extern "C" void wired_uart_mobile_connected_get_box_battery(void);
static bool g_ntt_mobile_reconnect_after_pairing_exit = false;

void app_ibrt_customif_ui_vender_event_handler_ind(uint8_t evt_type, uint8_t *buffer, uint8_t length)
{
    uint8_t subcode = evt_type;

    switch (subcode)
    {
        case HCI_DBG_SNIFFER_INIT_CMP_EVT_SUBCODE:
            break;

        case HCI_DBG_IBRT_CONNECTED_EVT_SUBCODE:
            break;

        case HCI_DBG_IBRT_DISCONNECTED_EVT_SUBCODE:
            break;

        case HCI_DBG_IBRT_SWITCH_COMPLETE_EVT_SUBCODE:
            break;

        case HCI_NOTIFY_CURRENT_ADDR_EVT_CODE:
            break;

        case HCI_DBG_TRACE_WARNING_EVT_CODE:
            break;

        case HCI_SCO_SNIFFER_STATUS_EVT_CODE:
            break;

        case HCI_DBG_RX_SEQ_ERROR_EVT_SUBCODE:
            break;

        case HCI_LL_MONITOR_EVT_CODE:
        {
            EARBUDS_TRACE(1,"[NTT_LL_MON] EVENT len=%u",(unsigned int)length);

            if (buffer != NULL && length >= 8)
            {
                EARBUDS_TRACE(4,"[NTT_LL_MON] DATA0=%02X %02X %02X %02X",buffer[0],buffer[1],buffer[2],buffer[3]);
                EARBUDS_TRACE(4,"[NTT_LL_MON] DATA1=%02X %02X %02X %02X",buffer[4],buffer[5],buffer[6],buffer[7]);
            }

        #if defined(__CONNECTIVITY_LOG_REPORT__)
            if (buffer != NULL && length > 3)
            {
                app_ibrt_if_update_link_monitor_info(&buffer[3]);
            }
        #endif

            break;
        }

        case HCI_GET_TWS_SLAVE_MOBILE_RSSI_CODE:
            break;

        default:
            break;
    }
}

/*****************************************************************************
 Prototype    : app_ibrt_customif_pairing_mode_entry
 Description  : indicate custom ui TWS pairing state entry
 Input        : void
 Output       : None
 Return Value :
 Calls        :
 Called By    :

 History        :
 Date         : 2019/3/15
 Author       : bestechnic
 Modification : Created function

*****************************************************************************/
extern "C" void ntt_pair_txpwr_boost_start(void);
extern "C" void ntt_pair_txpwr_boost_stop(void);

void app_ibrt_customif_pairing_mode_entry()
{
    if (!ntt_pairing_case_can_start())
    {
        EARBUDS_TRACE(5,
            "[NTT_PAIR_CASE] reject UI entry local=%d peer=%d tws=%d open=%d blocked=%d",
            ntt_case_state_get_local(), ntt_case_state_get_peer(),
            bts_tws_if_is_tws_link_connected(),
            g_ntt_pairing_open_seen, g_ntt_pairing_case_blocked);
        set_er_discover_connectable_status(0);
        enable_pair_status(0);
        app_bt_set_access_mode(BTIF_BAM_CONNECTABLE_ONLY);
        return;
    }
    ntt_pair_txpwr_boost_stop();
    app_ui_config_t* p_app_ui_config = app_ui_get_config();
    uint8_t select_sco_device = app_bt_audio_get_curr_playing_sco();
    uint8_t select_a2dp_device = app_bt_audio_get_curr_playing_a2dp();
    struct BT_DEVICE_T *curr_device = NULL;

EARBUDS_TRACE(0,
    "custom_ui pairing mode entry: disc_sco_during_paring %d",
    p_app_ui_config->pairing_with_disc_hf_cfg);

#ifdef BT_HFP_SUPPORT
    uint8_t hfp_dev = app_bt_audio_get_hfp_device_for_user_action();

    EARBUDS_TRACE(2,
        "[NTT_HFP_PAIR] pairing entry check curr_sco=%d hfp_dev=%d",
        select_sco_device,
        hfp_dev);

    if ((select_sco_device != BT_DEVICE_INVALID_ID) ||
        (hfp_dev != BT_DEVICE_INVALID_ID))
    {
        EARBUDS_TRACE(0,
            "[NTT_HFP_PAIR] call active, reject mobile pairing mode");
        return;
    }
#endif

#ifdef BESUI_BTMSG_EN
    besui_bt_msg_put(ENTER_PAIRMODE_EVENT, 0xff, BT_DEVICE_NUM);
#endif
    if (p_app_ui_config->pairing_with_disc_hf_cfg == IBRT_PAIRING_DISC_SCO && select_sco_device != BT_DEVICE_INVALID_ID)
    {
        g_device_id_need_resume_sco = select_sco_device;

        for (int i = 0; i < BT_DEVICE_NUM; ++i)
        {
            curr_device = app_bt_get_device(i);
            if (curr_device->hf_audio_state == BT_HFP_AUDIO_CON)
            {
                app_ibrt_if_hf_disc_audio_link(i);
            }
        }
    } else if (p_app_ui_config->pairing_with_disc_hf_cfg == IBRT_PAIRING_HF_HUNGUP) {
        for (int i = 0; i < BT_DEVICE_NUM; ++i)
        {
            curr_device = app_bt_get_device(i);
            if (curr_device->hf_audio_state == BT_HFP_AUDIO_CON)
            {
                app_ibrt_if_hf_call_hangup(i);
            }
        }
    }

    if (p_app_ui_config->pairing_with_pause_music && select_a2dp_device != BT_DEVICE_INVALID_ID ) {
        for (int i = 0; i < BT_DEVICE_NUM; ++i)
        {
            curr_device = app_bt_get_device(i);
            if (curr_device->a2dp_streamming)
            {
                app_ibrt_if_a2dp_send_pause(i);
            }
        }
    }

#if !defined(BESUI_TWS_EN) && !defined(BESUI_STEREO_EN)
#ifdef GFPS_ENABLED
    gfps_enter_fastpairing_mode();
#endif
#endif

    if (ibrt_mgr_status_changed_client_cb && ibrt_mgr_status_changed_client_cb->ibrt_mgr_pairing_mode_entry_hook) {
        ibrt_mgr_status_changed_client_cb->ibrt_mgr_pairing_mode_entry_hook();
    }
}

/*
 * NTT AFH 60-second Monitor
 *
 * Read Mobile + Peer AFH Channel Maps every 5 seconds.
 *
 * Duration : 60 seconds
 * Samples  : 0, 5, 10, ... 60 seconds
 *
 * Monitoring only.
 * Does not modify AFH assessment or IBRT role switching.
 */

#define NTT_AFH_MONITOR_INTERVAL_MS     1000
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
#define NTT_AFH_MONITOR_DURATION_MS     60000
extern "C" void ntt_handover_diag_event(uint32_t phase, uint32_t role);
#else
#define NTT_AFH_MONITOR_DURATION_MS     20000
#endif

static osTimerId ntt_afh_monitor_timer = NULL;

static bool ntt_afh_monitor_running = false;

static uint32_t ntt_afh_monitor_elapsed_ms = 0;


/*
 * Timer callback
 */
static void ntt_afh_monitor_timer_handler(void const *argument);
osTimerDef(NTT_AFH_MONITOR_TIMER,ntt_afh_monitor_timer_handler
);


/*
 * Stop monitoring
 */
void ntt_afh_monitor_stop(void)
{
    if (ntt_afh_monitor_timer != NULL)
    {
        osTimerStop(ntt_afh_monitor_timer);
    }

    if (ntt_afh_monitor_running)
    {
        EARBUDS_TRACE(1,"[NTT_AFH_MON] STOP elapsed=%u ms",ntt_afh_monitor_elapsed_ms);
    }

    ntt_afh_monitor_running = false;
}


/*
 * Timer callback
 */
static void ntt_afh_monitor_timer_handler(void const *argument)
{
    (void)argument;

    if (!ntt_afh_monitor_running)
    {
        return;
    }

    ntt_afh_monitor_elapsed_ms += NTT_AFH_MONITOR_INTERVAL_MS;
    EARBUDS_TRACE(1,"[NTT_AFH_MON] SAMPLE t=%u ms",ntt_afh_monitor_elapsed_ms);

    /*
     * Existing function dispatches AFH reading
     * to the Bluetooth thread.
     */
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
    ntt_handover_diag_event(8, ntt_afh_monitor_elapsed_ms);
#else
    ntt_afh_read_all_maps();
#endif

    /*
     * Stop after the final sample.
     */
    if (ntt_afh_monitor_elapsed_ms >= NTT_AFH_MONITOR_DURATION_MS)
    {
        ntt_afh_monitor_stop();
    }
}


/*
 * Start monitoring
 */
void ntt_afh_monitor_start(void)
{
    /*
     * Prevent repeated A2DP Streaming events
     * from restarting the 60-second monitor.
     */
    if (ntt_afh_monitor_running)
    {
        EARBUDS_TRACE(0,"[NTT_AFH_MON] already running");
        return;
    }

    /*
     * Create timer once.
     */
    if (ntt_afh_monitor_timer == NULL)
    {
        ntt_afh_monitor_timer = osTimerCreate(osTimer(NTT_AFH_MONITOR_TIMER),osTimerPeriodic,NULL);
        if (ntt_afh_monitor_timer == NULL)
        {
            EARBUDS_TRACE(0,"[NTT_AFH_MON] timer create failed");
            return;
        }
    }

    ntt_afh_monitor_elapsed_ms = 0;
    ntt_afh_monitor_running = true;
    EARBUDS_TRACE(0,"[NTT_AFH_MON] START duration=%u ms interval=%u ms",
                  (unsigned)NTT_AFH_MONITOR_DURATION_MS,
                  (unsigned)NTT_AFH_MONITOR_INTERVAL_MS);

    /*
     * Initial sample at t=0.
     */
    EARBUDS_TRACE(0,"[NTT_AFH_MON] SAMPLE t=0 ms");
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
    // A2DP_START_BASELINE is already queued by the streaming callback.
    EARBUDS_TRACE(0,"[NTT_TEST4A_AFH] t=0 use A2DP_START_BASELINE");
#else
    ntt_afh_read_all_maps();
#endif

    /*
     * Start periodic sampling.
     */
    osStatus status = osTimerStart(ntt_afh_monitor_timer,NTT_AFH_MONITOR_INTERVAL_MS);

    if (status != osOK)
    {
        EARBUDS_TRACE(1,"[NTT_AFH_MON] timer start failed status=%d",status);
        ntt_afh_monitor_running = false;
    }
}

#define NTT_ROLE_SWITCH_DELAY_MS 3000

static osTimerId ntt_role_switch_delay_timer = NULL;

static void ntt_role_switch_delay_handler(void const *param);

osTimerDef(NTT_ROLE_SWITCH_DELAY_TIMER,
           ntt_role_switch_delay_handler);

static void ntt_role_switch_delay_start(void)
{
    if (ntt_role_switch_delay_timer == NULL)
    {
        ntt_role_switch_delay_timer =
            osTimerCreate(osTimer(NTT_ROLE_SWITCH_DELAY_TIMER),
                          osTimerOnce,
                          NULL);
    }

    if (ntt_role_switch_delay_timer != NULL)
    {
        osTimerStop(ntt_role_switch_delay_timer);
        osTimerStart(ntt_role_switch_delay_timer,
                     NTT_ROLE_SWITCH_DELAY_MS);

        EARBUDS_TRACE(0,
            "[ROLE_SWITCH][OUT_OF_CASE] delay role switch %d ms",
            NTT_ROLE_SWITCH_DELAY_MS);
    }
}

static void ntt_role_switch_delay_handler(void const *param)
{
     EARBUDS_TRACE(0,
        "[ROLE_SWITCH][OUT_OF_CASE] timeout role=%d tws=%d mobile=%d",
        app_ibrt_if_get_ui_role(),
        bts_tws_if_is_tws_link_connected(),
        app_bt_ibrt_has_mobile_link_connected());

    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(0,
            "[ROLE_SWITCH][OUT_OF_CASE] cancel: tws disconnected");
        return;
    }

    if (app_ibrt_if_get_ui_role() != TWS_UI_MASTER)
    {
        EARBUDS_TRACE(0,
            "[ROLE_SWITCH][OUT_OF_CASE] cancel: not master");
        return;
    }

    if (!app_bt_ibrt_has_mobile_link_connected())
    {
        EARBUDS_TRACE(0,
            "[ROLE_SWITCH][OUT_OF_CASE] cancel: mobile disconnected");
        return;
    }

    EARBUDS_TRACE(0,
        "[ROLE_SWITCH][OUT_OF_CASE] request master to slave");

       osDelay(30);    
    bts_tws_if_disconnect_acl_link();

}
/*****************************************************************************
 Prototype    : app_ibrt_customif_pairing_mode_exit
 Description  : indicate custom ui TWS pairing state exit
 Input        : void
 Output       : None
 Return Value :
 Calls        :
 Called By    :

 History        :
 Date         : 2019/3/15
 Author       : bestechnic
 Modification : Created function

*****************************************************************************/
extern "C" void ntt_mobile_pairing_mode_exit(bool pairing_success);
extern void wired_uart_get_battery_level(void);

void app_ibrt_customif_pairing_mode_exit()
{
    bool mobile_connected = app_bt_ibrt_has_mobile_link_connected();
    bool first_no_mobile = ntt_first_no_mobile_pair_mode;
    bool user_manual = ntt_user_manual_pairing_request;
    app_ui_config_t *p_app_ui_config = app_ui_get_config();
    uint8_t resume_sco_device = g_device_id_need_resume_sco;
    EARBUDS_TRACE(5,"[NTT_PAIR] pairing mode exit first_no_mobile=%d manual=%d user_manual=%d mobile=%d reconnect_pending=%d",
        first_no_mobile,
        ntt_manual_pairing_mode,
        user_manual,
        mobile_connected,
        g_ntt_mobile_reconnect_after_pairing_exit);

    /*
     * ---------------------------------------------------------
     * CASE 1:
     * Factory Reset / no-mobile-record boot flow
     *
     * TWS pairing completion may trigger this SDK callback.
     *
     * This is NOT the end of MOBILE pairing.
     *
     * Do NOT:
     *   - set pair_status = 1
     *   - clear ntt_first_no_mobile_pair_mode
     *   - disable discoverable mode
     *
     * Instead:
     *   - keep first-no-mobile pairing active
     *   - remain GENERAL_ACCESSIBLE
     *   - immediately report pair=2 to charging case
     * ---------------------------------------------------------
     */
    if (first_no_mobile && !mobile_connected && !user_manual &&
        !g_ntt_mobile_reconnect_after_pairing_exit && ntt_pairing_case_can_start())
    {
        EARBUDS_TRACE(0,"[NTT_PAIR] TWS flow exit only -> keep first mobile pairing active");

        /*
         * Preserve first-pairing state.
         */
        ntt_first_no_mobile_pair_mode = true;
        ntt_manual_pairing_mode = true;

        /*
         * Allow new phone discovery / connection.
         */
        set_er_discover_connectable_status(1);

        /*
         * Important:
         * Ensure this is not interpreted as pair-finished.
         */
        set_pair_status(0);
        enable_pair_status(1);

        /*
         * Stay discoverable + connectable.
         */
        app_bt_set_access_mode(BTIF_BAM_GENERAL_ACCESSIBLE);

        app_bt_reset_delay_power_off();

        /*
         * TWS is now connected.
         *
         * wired_uart_get_battery_level():
         *
         * tws_connected = 1
         * first/manual  = 1
         * success       = 0
         *
         * => pair_status = 2
         *
         * Charging-case pairing LED starts blinking
         * immediately.
         */
        wired_uart_get_battery_level();

        EARBUDS_TRACE(4,"[NTT_PAIR] TWS flow exit handled discover=%d access=%d first_no_mobile=%d manual=%d",
            get_er_discover_connectable_status(),
            app_bt_get_curr_access_mode(),
            ntt_first_no_mobile_pair_mode,
            ntt_manual_pairing_mode);

        /*
         * IMPORTANT:
         * Do NOT call ntt_mobile_pairing_mode_exit()
         * in this path.
         *
         * Continue only with generic SDK cleanup below.
         */
        goto pairing_exit_common;
    }

    /*
     * ---------------------------------------------------------
     * CASE 2:
     * Real pairing-mode termination
     *
     * Includes:
     *   - pairing timeout
     *   - OUT_CASE forced exit
     *   - TWS disconnect recovery
     *
     * According to charging-case protocol:
     *
     * pair=1 means pairing flow has finished and
     * charging case must stop blinking its pairing LED.
     *
     * Real mobile connection success is also reported by:
     *
     * wired_uart_mobile_connected_get_box_battery()
     * ---------------------------------------------------------
     */

    EARBUDS_TRACE(0,"[NTT_PAIR] real pairing exit -> stop charging-case pairing LED");

    /*
     * false here means this callback itself is not used
     * to claim "phone authentication success".
     *
     * ntt_mobile_pairing_mode_exit() should nevertheless
     * send pair_status=1 according to your current
     * charging-case definition:
     *
     * pair=1 = pairing finished / LED OFF.
     */
    ntt_mobile_pairing_mode_exit(false);
    ntt_pair_txpwr_boost_start();

pairing_exit_common:

    EARBUDS_TRACE(3,"[NTT_PAIR] pairing exit common mobile=%d reconnect_pending=%d first_no_mobile=%d",
        app_bt_ibrt_has_mobile_link_connected(),
        g_ntt_mobile_reconnect_after_pairing_exit,
        ntt_first_no_mobile_pair_mode);

    /*
     * TWS peer disappeared while pairing mode was active.
     *
     * app_ui_exit_pairing_mode() is asynchronous,
     * therefore reconnect mobile only after this
     * pairing-exit callback.
     */
    if (g_ntt_mobile_reconnect_after_pairing_exit)
    {
        g_ntt_mobile_reconnect_after_pairing_exit = false;

        if (!app_bt_ibrt_has_mobile_link_connected() && !ntt_first_no_mobile_pair_mode)
        {
            EARBUDS_TRACE(0,"[NTT_TWS_DISC] pairing exit complete -> start mobile reconnect");
            app_bt_profile_connect_manager_opening_reconnect();
        }
        else
        {
            EARBUDS_TRACE(2,"[NTT_TWS_DISC] pairing exit reconnect canceled mobile=%d first_no_mobile=%d",
                app_bt_ibrt_has_mobile_link_connected(),
                ntt_first_no_mobile_pair_mode);
        }
    }

    /*
     * Restore SCO if SDK pairing entry disconnected it.
     */
    if ((p_app_ui_config->pairing_with_disc_hf_cfg == IBRT_PAIRING_DISC_SCO) && (resume_sco_device != BT_DEVICE_INVALID_ID))
    {
        app_ibrt_if_hf_create_audio_link(resume_sco_device);
    }

    g_device_id_need_resume_sco = BT_DEVICE_INVALID_ID;

    if (ibrt_mgr_status_changed_client_cb && ibrt_mgr_status_changed_client_cb ->ibrt_mgr_pairing_mode_exit_hook)
    {
        ibrt_mgr_status_changed_client_cb ->ibrt_mgr_pairing_mode_exit_hook();
    }
}

void app_ibrt_customif_pairing_mode_timeout_pre_callback()
{
    EARBUDS_TRACE(0,"custom_ui pairing timeout pre");
    if (ibrt_mgr_status_changed_client_cb && ibrt_mgr_status_changed_client_cb->ibrt_mgr_pairing_mode_timeout_pre_hook) {
        ibrt_mgr_status_changed_client_cb->ibrt_mgr_pairing_mode_timeout_pre_hook();
    }
}

void app_ibrt_customif_pairing_mode_timeout_post_callback()
{
    EARBUDS_TRACE(0,"custom_ui pairing timeout post");
    if (ibrt_mgr_status_changed_client_cb && ibrt_mgr_status_changed_client_cb->ibrt_mgr_pairing_mode_timeout_post_hook) {
        ibrt_mgr_status_changed_client_cb->ibrt_mgr_pairing_mode_timeout_post_hook();
    }
}

void app_ibrt_customif_global_state_callback(ibrt_global_state_change_event *state)
{
    EARBUDS_TRACE(0,"custom_ui global_status changed = %d", state->state);

    switch (state->state)
    {
        case IBRT_BLUETOOTH_ENABLED:
            break;
        case IBRT_BLUETOOTH_DISABLED:
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_global_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_global_state_changed(state);
    }
}


static void _close_some_chnls_when_both_a2dp_hfp_closed(const bt_bdaddr_t *addr, uint8_t device_id)
{
#ifdef __IAG_BLE_INCLUDE__
    if (app_bt_is_a2dp_disconnected(device_id) &&
#ifdef BT_HFP_SUPPORT
        app_bt_is_hfp_disconnected(device_id) &&
#endif
        app_bt_is_profile_connected_before(device_id)) {

#if defined(__GATT_OVER_BR_EDR__)
        if (app_btgatt_over_br_edr_enabled() &&
            app_btgatt_is_connected(device_id)) {
            app_btgatt_disconnect(device_id);
        }
#endif

#ifdef __AI_VOICE__
        ai_spp_enumerate_disconnect_service((uint8_t *)addr, device_id);
#endif
#ifdef GFPS_ENABLED
        gfps_disconnect(SET_BT_ID(device_id));
#endif
    }
#endif
}

#ifdef BESUI_BTMSG_EN
void besui_a2dp_state_event(const bt_bdaddr_t* addr, ibrt_conn_a2dp_state_change *state)
{
    EARBUDS_TRACE(0,"%s, a2dp_state = %d", __func__, state->a2dp_state);
    if(state->a2dp_state == IBRT_CONN_A2DP_OPEN)
    {
        nv_record_all_ddbrec_print();
        if(!app_bt_get_mobile_connected_status(state->device_id))
        {
            app_bt_set_mobile_connected_status(state->device_id, true);
            app_bt_set_mobile_connected_info(state->device_id, (uint8_t*)addr);
            besui_bt_msg_put(PHONE_CONNECTED_EVENT, 0xff, state->device_id);

            uint8_t device_id = app_bt_compare_openreconnect_addr((uint8_t*)addr);
            if(device_id < BT_DEVICE_NUM)
            {
                app_bt_mobile_set_openreconnect_info(device_id, CONNECT_DEFAULT, false);
            }

            device_id = app_bt_compare_reconnect_addr((uint8_t*)addr);
            if(device_id < BT_DEVICE_NUM)
            {
                app_bt_mobile_clear_reconnect_info(device_id);
            }

            if(besui_get_profile_conn_num() >= BT_DEVICE_NUM)
            {
                EARBUDS_TRACE(0,"connected two device, need clear reconnect flag");
                app_bt_mobile_set_openreconnect_info(device_id, CONNECT_DEFAULT, true);
                app_bt_mobile_clear_reconnect_info(0);
                app_bt_mobile_clear_reconnect_info(1);
            }
        }
    }
    else if(state->a2dp_state == IBRT_CONN_A2DP_SUSPENED)
    {
#ifdef BESUI_APP_EN
#if defined(VOICE_ASSIST_CUSTOM_LEAK_DETECT)
#ifdef TOTA_v2
        if(app_tota_get_detect_flag())
        {
            app_tota_start_leak_detect();
            app_tota_set_leak_detect_value();
        }
#endif
#endif
#endif
    }
}

void besui_hfp_state_event(const bt_bdaddr_t* addr, ibrt_conn_hfp_state_change *state)
{
    EARBUDS_TRACE(0,"%s, hfp_state = %d", __func__, state->hfp_state);
    if(!app_bt_get_mobile_connected_status(state->device_id))
    {
        app_bt_set_mobile_connected_status(state->device_id, true);
        app_bt_set_mobile_connected_info(state->device_id, (uint8_t*)addr);
        besui_bt_msg_put(PHONE_CONNECTED_EVENT, 0xff, state->device_id);

        uint8_t device_id = app_bt_compare_openreconnect_addr((uint8_t*)addr);
        if(device_id < BT_DEVICE_NUM)
        {
            app_bt_mobile_set_openreconnect_info(device_id, CONNECT_DEFAULT, false);
        }

        device_id = app_bt_compare_reconnect_addr((uint8_t*)addr);
        if(device_id < BT_DEVICE_NUM)
        {
            app_bt_mobile_clear_reconnect_info(device_id);
        }

        if(besui_get_profile_conn_num() >= BT_DEVICE_NUM)
        {
            EARBUDS_TRACE(0,"connected two device, need clear reconnect flag");
            app_bt_mobile_set_openreconnect_info(device_id, CONNECT_DEFAULT, true);
            app_bt_mobile_clear_reconnect_info(0);
            app_bt_mobile_clear_reconnect_info(1);
        }
    }
}
#endif

#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
extern "C" void ntt_handover_diag_event(uint32_t phase, uint32_t role);
#endif

#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
extern "C" void ntt_test4b_handover_event(const bt_bdaddr_t *addr, bool complete);
#endif

/* v0.9.50_pair_connect_Test1: read-only direct mobile ACL role diagnostics.
 * Never substitute an IBRT/snoop handle or request a role switch here.
 */
static void ntt_mobile_acl_role_diag(const char *event, const bt_bdaddr_t *addr,
                                     uint8_t device_id, uint8_t reason)
{
#if defined(IBRT) && !defined(BQB_PTS_TEST)
    if (addr == NULL || !bts_bt_if_is_dev_link_connected(addr))
    {
        EARBUDS_TRACE(0, "[NTT_MOBILE_ROLE] %s dev=%u reason=0x%02x direct_acl=0 ui_role=%d",
                      event, device_id, reason, app_ibrt_if_get_ui_role());
        return;
    }

    uint16_t handle = bts_bt_if_get_dev_acl_handle(addr);
    if (handle == 0 || handle == BT_INVALID_CONN_HANDLE)
    {
        EARBUDS_TRACE(0, "[NTT_MOBILE_ROLE] %s dev=%u reason=0x%02x invalid_hdl=0x%04x",
                      event, device_id, reason, handle);
        return;
    }

    btif_remote_device_t *rdev = btif_me_get_remote_device_by_handle(handle);
    if (rdev == NULL)
    {
        EARBUDS_TRACE(0, "[NTT_MOBILE_ROLE] %s dev=%u reason=0x%02x hdl=0x%04x role_unavailable",
                      event, device_id, reason, handle);
        return;
    }

    btif_connection_role_t current = btif_me_get_current_role(rdev);
    btif_connection_role_t stored = btif_me_get_remote_device_role(rdev);
    const char *role = current == BTIF_BCR_MASTER ? "MASTER" :
                       current == BTIF_BCR_SLAVE ? "SLAVE" : "OTHER";
    EARBUDS_TRACE(0, "[NTT_MOBILE_ROLE] %s dev=%u reason=0x%02x direct_acl=1 hdl=0x%04x role=%s current=%d stored=%d ui_role=%d",
                  event, device_id, reason, handle, role, current, stored,
                  app_ibrt_if_get_ui_role());
#else
    (void)event;
    (void)addr;
    (void)device_id;
    (void)reason;
#endif
}

void app_ibrt_customif_a2dp_callback(const bt_bdaddr_t* addr, ibrt_conn_a2dp_state_change *state)
{
    if (addr != NULL)
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui a2dp_status changed = %d addr:%02x:%02x:*:*:*:%02x",
            state->device_id, state->a2dp_state, addr->address[0], addr->address[1], addr->address[5]);
    }
    else
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui a2dp_status changed = %d addr is NULL",
            state->device_id, state->a2dp_state);
    }

    if (state->a2dp_state == IBRT_CONN_A2DP_IDLE || state->a2dp_state == IBRT_CONN_A2DP_CLOSED)
    {
        _close_some_chnls_when_both_a2dp_hfp_closed(addr, state->device_id);
    }

#ifdef BESUI_BTMSG_EN
    besui_a2dp_state_event(addr, state);
#endif
    switch(state->a2dp_state)
    {
        case IBRT_CONN_A2DP_IDLE:
            break;
        case IBRT_CONN_A2DP_OPEN:
            ntt_mobile_acl_role_diag("A2DP_OPEN", addr, state->device_id, 0);
            if(bts_bt_if_is_dev_link_connected(addr))
            {
                app_bt_get_remote_device_name(addr);
            }
            EARBUDS_TRACE(0,
                "[NTT_MOBILE_INFO] A2DP open, role=%d tws=%d mobile=%d",
                app_ibrt_if_get_ui_role(),
                bts_tws_if_is_tws_link_connected(),
                app_bt_ibrt_has_mobile_link_connected());

            if (bts_tws_if_is_tws_link_connected() &&
                    app_ibrt_if_get_ui_role() == TWS_UI_MASTER)
            {
                EARBUDS_TRACE(0,
                    "[ROLE_SWITCH][OUT_OF_CASE] A2DP open role master");

                if (out_of_case_reconnect)   
                {
                    ntt_role_switch_delay_start();
                }                    
            }
            break;
        case IBRT_CONN_A2DP_CODEC_CONFIGURED:
            ntt_mobile_acl_role_diag("A2DP_CODEC_CONFIGURED", addr, state->device_id, 0);
            EARBUDS_TRACE(0,
                "[NTT_MOBILE_INFO] A2DP codec configured, role=%d tws=%d mobile=%d",
                app_ibrt_if_get_ui_role(),
                bts_tws_if_is_tws_link_connected(),
                app_bt_ibrt_has_mobile_link_connected());

            if (bts_tws_if_is_tws_link_connected() &&
                    app_ibrt_if_get_ui_role() == TWS_UI_MASTER)
            {
                EARBUDS_TRACE(0,
                    "[ROLE_SWITCH][OUT_OF_CASE] A2DP codec configured role master");

                if (out_of_case_reconnect)   
                {
                    ntt_role_switch_delay_start();
                }                    
            }
            EARBUDS_TRACE(0,"custom_ui delay report support %d", state->delay_report_support);
            break;
        case IBRT_CONN_A2DP_STREAMING:
            ntt_mobile_acl_role_diag("A2DP_START", addr, state->device_id, 0);
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
            ntt_handover_diag_event(7, 0xff);
#endif
            EARBUDS_TRACE(0,"[NTT_AFH] A2DP STREAMING, IBRT=%d, ASSESS=ON",bts_ibrt_if_is_ibrt_link_connected(addr));

            bt_drv_reg_op_afh_assess_en(true);
            /*
            * NTT AFH Test Group C
            *
            * Restore BES SDK original AFH Assessment control.
            *
            * AFH Assessment is managed by the BES Earbuds UI Library.
            *
            * Do NOT call:
            * bt_drv_reg_op_afh_assess_en()
            *
            * Only monitor the actual AFH Channel Map.
            */

#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
            ntt_afh_monitor_start();
#endif

            break;
        case IBRT_CONN_A2DP_SUSPENED:
        {
            if (app_bt_audio_count_streaming_a2dp() == 0)
            {
                EARBUDS_TRACE(0,"[NTT_AFH_MON] A2DP suspended, stop monitor");
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
                ntt_afh_monitor_stop();
#endif
            }

            break;
        }
        case IBRT_CONN_A2DP_CLOSED:
            if (app_bt_audio_count_streaming_a2dp() == 0) 
			{
                bt_drv_reg_op_afh_assess_en(false);
                EARBUDS_TRACE(0,"[NTT_AFH_MON] A2DP closed, stop monitor");
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
                ntt_afh_monitor_stop();
#endif
			}
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_a2dp_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_a2dp_state_changed(addr, state);
    }
}

void app_ibrt_customif_hfp_callback(const bt_bdaddr_t* addr, ibrt_conn_hfp_state_change *state)
{
#ifdef BT_HFP_SUPPORT
    if (addr != NULL)
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui hfp_status changed = %d addr:%02x:%02x:*:*:*:%02x",
            state->device_id, state->hfp_state, addr->address[0], addr->address[1], addr->address[5]);
    }
    else
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui hfp_status changed = %d addr is NULL",
            state->device_id, state->hfp_state);
    }
#ifdef BESUI_BTMSG_EN
    besui_hfp_state_event(addr, state);
#endif
    switch(state->hfp_state)
    {
        case IBRT_CONN_HFP_SLC_DISCONNECTED:
            _close_some_chnls_when_both_a2dp_hfp_closed(addr, state->device_id);
            break;
        case IBRT_CONN_HFP_SLC_OPEN:
            break;
        case IBRT_CONN_HFP_SCO_OPEN:
            break;
        case IBRT_CONN_HFP_SCO_CLOSED:
            break;

        case IBRT_CONN_HFP_RING_IND:
            break;

        case IBRT_CONN_HFP_CALL_IND:
            break;

        case IBRT_CONN_HFP_CALLSETUP_IND:
            break;

        case IBRT_CONN_HFP_CALLHELD_IND:
            break;

        case IBRT_CONN_HFP_CIEV_SERVICE_IND:
            break;

        case IBRT_CONN_HFP_CIEV_SIGNAL_IND:
            break;

        case IBRT_CONN_HFP_CIEV_ROAM_IND:
            break;

        case IBRT_CONN_HFP_CIEV_BATTCHG_IND:
            break;

        case IBRT_CONN_HFP_SPK_VOLUME_IND:
            break;

        case IBRT_CONN_HFP_MIC_VOLUME_IND:
            break;

        case IBRT_CONN_HFP_IN_BAND_RING_IND:
            EARBUDS_TRACE(0,"%s is in-band ring %d",__func__, state->in_band_ring_enable);
            app_ibrt_if_BSIR_command_event(state->in_band_ring_enable);
            break;

        case IBRT_CONN_HFP_VR_STATE_IND:
            break;

        case IBRT_CONN_HFP_AT_CMD_COMPLETE:
            break;

        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_hfp_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_hfp_state_changed(addr, state);
    }
#endif
}

void app_ibrt_customif_avrcp_callback(const bt_bdaddr_t* addr, ibrt_conn_avrcp_state_change *state)
{
    if (addr != NULL)
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui avrcp_status changed = %d addr:%02x:%02x:*:*:*:%02x",
            state->device_id, state->avrcp_state, addr->address[0], addr->address[1], addr->address[5]);
    }
    else
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui avrcp_status changed = %d addr is NULL",
            state->device_id, state->avrcp_state);
    }

    switch(state->avrcp_state)
    {
        case IBRT_CONN_AVRCP_DISCONNECTED:
            break;
        case IBRT_CONN_AVRCP_CONNECTED:
            break;
        case IBRT_CONN_AVRCP_VOLUME_UPDATED:
            EARBUDS_TRACE(0,"custom_ui volume %d %d%%", state->volume, state->volume*100/128);
            break;
        case IBRT_CONN_AVRCP_REMOTE_CT_0104:
            EARBUDS_TRACE(0,"custom_ui remote ct 1.4 support %d volume %d", state->support, state->volume);
            break;
        case IBRT_CONN_AVRCP_REMOTE_SUPPORT_PLAYBACK_STATUS_CHANGED_EVENT:
            EARBUDS_TRACE(0,"custom_ui playback status support %d", state->support);
            break;
        case IBRT_CONN_AVRCP_PLAYBACK_STATUS_CHANGED:
            EARBUDS_TRACE(0,"custom_ui playback status %d", state->playback_status);
            break;
        case IBRT_CONN_AVRCP_PLAY_STATUS_CHANGED:
            EARBUDS_TRACE(0,"custom_ui playStatus=%d, pos/totle=[%d/%d]", state->playback_status, state->play_position, state->play_length);
            break;
        case IBRT_CONN_AVRCP_PLAY_POS_CHANGED:
            EARBUDS_TRACE(0,"custom_ui playPos=%d", state->play_position);
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_avrcp_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_avrcp_state_changed(addr, state);
    }
}

void app_ibrt_customif_avrcp_media_info_callback(const bt_bdaddr_t *addr, const avrcp_adv_rsp_parms_t *mediainforsp)
{
    EARBUDS_TRACE(0,"custom_ui [%02x:%02x:*:*:*:%02x] Media info update.",
          addr->address[0], addr->address[1], addr->address[5]);

    uint8_t num_of_elements = mediainforsp->element.numIds;
    for (int i = 0; i < num_of_elements && i < BTIF_AVRCP_NUM_MEDIA_ATTRIBUTES; i++) {
        if (mediainforsp->element.txt[i].length > 0) {
            EARBUDS_TRACE(0,"custom_ui MediaInfo:[%d] %s %d: %s", i,
                  avrcp_get_track_element_name(mediainforsp->element.txt[i].attrId),
                  mediainforsp->element.txt[i].length, mediainforsp->element.txt[i].string);
        }
    }
}

void app_ibrt_customif_tws_on_paring_state_changed(ibrt_conn_pairing_state state,uint8_t reason_code)
{
    POSSIBLY_UNUSED TWS_UI_ROLE_E ui_role = bts_core_get_ui_role();

    EARBUDS_TRACE(0,"custom_ui tws pairing_state changed = %d with reason 0x%x,role=%d",state,reason_code, ui_role);

    switch(state)
    {
        case IBRT_CONN_PAIRING_IDLE:
            break;
        case IBRT_CONN_PAIRING_IN_PROGRESS:
            break;
        case IBRT_CONN_PAIRING_COMPLETE:
#ifdef MEDIA_PLAYER_SUPPORT
#ifndef BESUI_TWS_EN
            if (app_ibrt_if_is_ui_slave() && (bes_bt_tws_besaud_is_connected()))
            {
                //media_PlayAudio(AUD_ID_BT_PAIRING_SUC, 0);
            }
#endif
#endif
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_tws_pairing_changed) {
        ibrt_link_status_changed_client_cb->ibrt_tws_pairing_changed(state, reason_code);
    }
}

#ifdef BESUI_BTMSG_EN
void besui_tws_state_event(ibrt_conn_tws_conn_state_event *state, uint8_t reason_code)
{
	EARBUDS_TRACE(0, "[UICONN]%s, state = %d, reason_code = %d", __func__, state->state.acl_state, reason_code);
    if(state->state.acl_state == IBRT_CONN_ACL_DISCONNECTED
    || state->state.acl_state == IBRT_CONN_ACL_PROFILES_CONNECTED)
    {
        besui_bt_msg_put(TWS_STATUS_EVENT, 0xff, 0);        
    }

    switch (state->state.acl_state)
    {
        case IBRT_CONN_ACL_DISCONNECTED:
            besui_bt_msg_put(TWS_DISCONNECTED_EVENT, reason_code, BT_DEVICE_NUM);
            EARBUDS_TRACE(0, "[NTT_USER_SYNC] besui_tws_state_event IBRT_CONN_ACL_DISCONNECTED ");
            break;
        case IBRT_CONN_ACL_PROFILES_CONNECTED:
            EARBUDS_TRACE(0, "[NTT_USER_SYNC] besui_tws_state_event IBRT_CONN_ACL_PROFILES_CONNECTED ");
#ifdef USER_TOTA_SPP_SYNC_KEY_EN
            if(app_ibrt_if_is_ui_master())
                tota_spp_aeskey_to_slave();
#endif
            besui_bt_msg_put(TWS_CONNECTED_EVENT, 0xff, BT_DEVICE_NUM);
            break;
        case IBRT_CONN_ACL_AUTH_COMPLETE:
                EARBUDS_TRACE(0, "[NTT_USER_SYNC] besui_tws_state_event IBRT_CONN_ACL_AUTH_COMPLETE ");
            break;
        default:
            break;
    }
}
#endif

#ifdef IBRT
#define NTT_USER_SETTING_SYNC_DELAY_MS    2000

static osTimerId ntt_user_setting_sync_timer = NULL;
static bool ntt_user_setting_synced_once = false;

static void ntt_user_setting_sync_timer_handler(void const *param)
{
    if (ntt_user_setting_synced_once)
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC] skip, already synced once");
        return;
    }

    if (!app_ibrt_middleware_is_ui_slave())
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC] delayed sync user settings");

        ntt_user_setting_synced_once = true;
        ntt_master_sync_all_user_settings_to_peer();
    }
    else
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC] skip, role is slave");
    }
}

osTimerDef(NTT_USER_SETTING_SYNC_TIMER,
           ntt_user_setting_sync_timer_handler);

static void ntt_user_setting_sync_delay_start(void)
{
    if (ntt_user_setting_synced_once)
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC] skip start, already synced once");
        return;
    }

    if (ntt_user_setting_sync_timer == NULL)
    {
        ntt_user_setting_sync_timer =
            osTimerCreate(osTimer(NTT_USER_SETTING_SYNC_TIMER),
                          osTimerOnce,
                          NULL);
    }

    if (ntt_user_setting_sync_timer == NULL)
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC] delay timer create failed");
        return;
    }

    osTimerStop(ntt_user_setting_sync_timer);
    osTimerStart(ntt_user_setting_sync_timer,
                 NTT_USER_SETTING_SYNC_DELAY_MS);

    EARBUDS_TRACE(0,
        "[NTT_USER_SYNC] delay start %d ms",
        NTT_USER_SETTING_SYNC_DELAY_MS);
}
#endif

#ifdef IBRT

#define NTT_EQ6_RESYNC_DELAY_MS    2000

extern "C" void ntt_eq6_resync_to_peer(void);

static osTimerId ntt_eq6_resync_timer = NULL;

static void ntt_eq6_resync_timer_handler(void const *param)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(0,"[EQ6][RESYNC] skip, TWS disconnected");
        return;
    }

    if (app_ibrt_middleware_is_ui_slave())
    {
        EARBUDS_TRACE(0,"[EQ6][RESYNC] skip, local is Slave");
        return;
    }

    EARBUDS_TRACE(0,"[EQ6][RESYNC] TWS connected, sync EQ6");
    ntt_eq6_resync_to_peer();
}

osTimerDef(NTT_EQ6_RESYNC_TIMER,ntt_eq6_resync_timer_handler);

static void ntt_eq6_resync_delay_start(void)
{
    if (ntt_eq6_resync_timer == NULL)
    {
        ntt_eq6_resync_timer = osTimerCreate(osTimer(NTT_EQ6_RESYNC_TIMER),osTimerOnce,NULL);
    }

    if (ntt_eq6_resync_timer == NULL)
    {
        EARBUDS_TRACE(0,"[EQ6][RESYNC] timer create failed");
        return;
    }

    osTimerStop(ntt_eq6_resync_timer);
    osTimerStart(ntt_eq6_resync_timer,NTT_EQ6_RESYNC_DELAY_MS);
    EARBUDS_TRACE(0,"[EQ6][RESYNC] timer start 2000ms");
}

static void ntt_eq6_resync_delay_stop(void)
{
    if (ntt_eq6_resync_timer != NULL)
    {
        osTimerStop(ntt_eq6_resync_timer);
    }
}

#endif

void app_ibrt_customif_tws_on_acl_state_changed(ibrt_conn_tws_conn_state_event *state, uint8_t reason_code)
{
    EARBUDS_TRACE(0,"custom_ui tws acl state changed = %d with reason 0x%x role %d", state->state.acl_state, reason_code, state->current_role);

#ifdef BESUI_BTMSG_EN
    besui_tws_state_event(state, reason_code);
#endif

#if defined(A2DP_AUDIO_STEREO_MIX_CTRL)
    if (state->state.acl_state == IBRT_CONN_ACL_CONNECTED) {
        a2dp_audio_stereo_set_mix(false);
    } else if (state->state.acl_state == IBRT_CONN_ACL_DISCONNECTED) {
        a2dp_audio_stereo_set_mix(true);
    }
#endif

    switch (state->state.acl_state)
    {
        case IBRT_CONN_ACL_CONNECTED:
            break;
        case IBRT_CONN_ACL_PROFILES_CONNECTED:
        {
            EARBUDS_TRACE(
                0,
                "[NTT_USER_SYNC] "
                "app_ibrt_customif_tws_on_acl_state_changed "
                "IBRT_CONN_ACL_PROFILES_CONNECTED");

            /*
            * 1. 保留原本充電盒狀態同步
            */
            ntt_case_state_sync_resend();

            /*
            * 2. 保留原本手機電量推送
            */
            if (app_bt_ibrt_has_mobile_link_connected())
            {
                sparrow_push_battery_level_notify(false);
            }

        #ifdef IBRT
            {
                uint8_t ui_role =
                    app_ibrt_if_get_ui_role();

                EARBUDS_TRACE(
                    1,
                    "[NTT_RECONNECT] "
                    "TWS profiles connected role=%d",
                    ui_role);

                if (ui_role == TWS_UI_MASTER)
                {
                    /*
                    * MASTER:
                    * 保留原本使用者設定與 EQ6 同步
                    */
                    ntt_user_setting_sync_delay_start();
                    ntt_eq6_resync_delay_start();

                    EARBUDS_TRACE(
                        0,
                        "[NTT_RECONNECT] "
                        "TWS profiles ready -> "
                        "MASTER start opening reconnect");

                    /*
                     * Test13: allow OTA boot recovery, UART 0x07, or
                     * a released case-close latch. Otherwise IN_CASE
                     * keeps the existing no-reconnect protection.
                     */
                    const bool ota_recovery = ntt_ota_mobile_reconnect_authorized();
                    const bool uart07 = ntt_case_open_reconnect_authorized();
                    const bool latch_closed = pmu_ntt_case_closed_latch_get();
                    const bool in_case =
                        (ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE);

                    if (in_case && latch_closed && !uart07 && !ota_recovery)
                    {
                        EARBUDS_TRACE(0,
                            "[NTT_INBOX][TEST13] TWS profiles: skip mobile reconnect");
                    }
                    else if (!app_bt_ibrt_has_mobile_link_connected() &&
                             !ntt_first_no_mobile_pair_mode &&
                             !ntt_manual_pairing_mode)
                    {
                        EARBUDS_TRACE(0,
                            "[NTT_RECONNECT][TEST13] MASTER opening reconnect latch=%d UART07=%d ota=%d",
                            latch_closed, uart07, ota_recovery);
                        app_bt_profile_connect_manager_opening_reconnect();
                    }
                }
                else if (ui_role == TWS_UI_SLAVE)
                {
                    /*
                    * SLAVE:
                    * TWS Profiles Connected 後
                    * 立即強制同步有效電量給 MASTER
                    */

                    if (app_battery_is_measurement_valid())
                    {
                        uint8_t percent = app_battery_get_precise_percent();

                        if (percent <= 100)
                        {
                            EARBUDS_TRACE(1,"[BAT_SYNC][TWS_CONNECTED] SLAVE force percent=%d",percent);

                            app_ibrt_customif_cmd_sync_battery_level_force(percent);
                        }
                        else
                        {
                            EARBUDS_TRACE(1,"[BAT_SYNC][TWS_CONNECTED] invalid percent=%d",percent);
                        }
                    }
                    else
                    {
                        EARBUDS_TRACE(0,"[BAT_SYNC][TWS_CONNECTED] ADC not ready, wait first valid");
                    }

                    EARBUDS_TRACE(1,"[NTT_RECONNECT] TWS profiles ready -> SLAVE skip opening reconnect role=%d",ui_role);
                }
                else
                {
                    EARBUDS_TRACE(1,"[NTT_RECONNECT] unexpected UI role=%d",ui_role);
                }
            }
        #endif
        }
        break;
        case IBRT_CONN_ACL_AUTH_COMPLETE:
                EARBUDS_TRACE(0, "[NTT_USER_SYNC] app_ibrt_customif_tws_on_acl_state_changed IBRT_CONN_ACL_AUTH_COMPLETE ");
            break;
        case IBRT_CONN_ACL_DISCONNECTED:
        {
            EARBUDS_TRACE(0,"[NTT_USER_SYNC] app_ibrt_customif_tws_on_acl_state_changed IBRT_CONN_ACL_DISCONNECTED");
#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
            ntt_test4b_handover_event(NULL, false);
#endif
            ntt_hfp_battery_role_set_armed(false);
            ntt_app_battery_peer_link_lost();
            bool mobile_connected = app_bt_ibrt_has_mobile_link_connected();
            bool pairing = app_ui_in_pairing_mode();
            EARBUDS_TRACE(0,"[NTT_TWS_DISC] mobile=%d pairing=%d manual=%d first_no_mobile=%d reason=0x%x",
                mobile_connected,
                pairing,
                ntt_manual_pairing_mode,
                ntt_first_no_mobile_pair_mode,
                reason_code);

            if (mobile_connected)
            {
                EARBUDS_TRACE(0,"[BAT31] TWS peer disconnected -> push peer=FF");
                sparrow_push_battery_level_notify(true);
                ntt_eq6_resync_delay_stop();
            }
            else
            {
                EARBUDS_TRACE(1,"[BAT31] TWS peer disconnected, no local mobile link");

                /*
                * NTT:
                *
                * Peer disappeared while local ear has no mobile link.
                *
                * Do NOT interfere with:
                * 1. Manual pairing requested by user
                * 2. First boot / no-mobile-record pairing
                */
                if (!ntt_manual_pairing_mode && !ntt_first_no_mobile_pair_mode)
                {
                    if (pairing)
                    {
                        /*
                        * SDK refuses internal mobile reconnect while
                        * pairing mode is still active.
                        *
                        * Request pairing exit first, then reconnect
                        * from app_ibrt_customif_pairing_mode_exit().
                        */
                        g_ntt_mobile_reconnect_after_pairing_exit = true;
                        EARBUDS_TRACE(0,"[NTT_TWS_DISC] pairing active -> exit pairing first, mobile reconnect pending=1");
                        /*
                        * TWS peer disconnect is NOT mobile pairing success.
                        */
                        app_ui_exit_pairing_mode(false);
                    }
                    else
                    {
                        /*
                        * Pairing is already inactive.
                        * Reconnect phone immediately.
                        */
                        g_ntt_mobile_reconnect_after_pairing_exit = false;
                        EARBUDS_TRACE(0,"[NTT_TWS_DISC] pairing=0 -> start mobile reconnect now");
                        app_bt_profile_connect_manager_opening_reconnect();
                    }
                }
                else
                {
                    EARBUDS_TRACE(0,"[NTT_TWS_DISC] skip mobile reconnect manual=%d first_no_mobile=%d",ntt_manual_pairing_mode,ntt_first_no_mobile_pair_mode);
                }
            }

            break;
        }
        case IBRT_CONN_ACL_CONNECTING_CANCELED:
            break;
        case IBRT_CONN_ACL_CONNECTING_FAILURE:
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_tws_acl_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_tws_acl_state_changed(state, reason_code);
    }
}

#ifdef BESUI_BTMSG_EN
void besui_mobile_state_event(const bt_bdaddr_t *addr, ibrt_mobile_conn_state_event *state, uint8_t reason_code)
{
	EARBUDS_TRACE(0, "[UICONN]%s, state = %d, reason_code = %d", __func__, state->state.acl_state, reason_code);
    uint8_t device_id = BT_DEVICE_NUM;
    uint8_t reconnect_device_id = BT_DEVICE_NUM;

    switch (state->state.acl_state)
    {
        case IBRT_CONN_ACL_DISCONNECTED:
            EARBUDS_TRACE(0, "[NTT_USER_SYNC] besui_mobile_state_event IBRT_CONN_ACL_DISCONNECTED ");
            uictl.auth_start_flag = 0;
            if(reason_code == 0x08)
            {
                device_id = app_bt_compare_connect_addr((uint8_t*)addr);
                if(device_id < BT_DEVICE_NUM)
                {
                    app_bt_clear_mobile_connect_info(device_id);
                    device_id = app_bt_compare_openreconnect_addr((uint8_t*)addr);
                    if(device_id < BT_DEVICE_NUM) //may be disconnected addr is reconnect addr.so clear status
                        app_bt_mobile_clear_openreconnect_info(device_id, false);
                    besui_bt_msg_put(PHONE_DISCONECTED_EVENT, reason_code, device_id);
                }

                device_id = app_bt_compare_reconnect_addr((uint8_t*)addr);
                if(device_id >= BT_DEVICE_NUM)
                {
                    if(app_bt_get_reconnected_type() == 3) //two device reconnecting
                    {}
                    else if(app_bt_get_reconnected_type() == 2) //device id 1 is reconnecting
                        app_bt_mobile_set_reconnect_info(0, (uint8_t*)addr);
                    else if(app_bt_get_reconnected_type() == 1) //device id 0 is reconnecting
                        app_bt_mobile_set_reconnect_info(1, (uint8_t*)addr);
                    else if(app_bt_get_reconnected_type() == 0)  //no reconnecting
                        app_bt_mobile_set_reconnect_info(0, (uint8_t*)addr);
                }
            }
            else
            {
                device_id = app_bt_compare_connect_addr((uint8_t*)addr);
                EARBUDS_TRACE(0, "[UIBT]%s, connect device_id=%d", __func__, device_id);
                if(device_id < BT_DEVICE_NUM)
                {
                    app_bt_clear_mobile_connect_info(device_id);
                    device_id = app_bt_compare_openreconnect_addr((uint8_t*)addr);
                    EARBUDS_TRACE(0, "[UIBT]%s, openreconnect device_id=%d", __func__, device_id);
                    if(device_id < BT_DEVICE_NUM) //may be disconnected addr is reconnect addr.so clear status
                        app_bt_mobile_clear_openreconnect_info(device_id, false);
                    besui_bt_msg_put(PHONE_DISCONECTED_EVENT, reason_code, device_id);
                }
                else
                {
                    device_id = app_bt_compare_openreconnect_addr((uint8_t*)addr);
                    if(device_id < BT_DEVICE_NUM)
                        besui_bt_msg_put(PHONE_DISCONECTED_EVENT, reason_code, device_id);
                    //else
                        //besui_bt_msg_put(PHONE_DISCONECTED_EVENT, reason_code, BT_DEVICE_NUM);
                }
            }
#ifdef BESUI_PROMPT_ISSUE_EN
            prompt_set_flag(false);
#endif
            break;
        case IBRT_CONN_ACL_CONNECTING_CANCELED:
            uictl.auth_start_flag = 0;
            break;
        case IBRT_CONN_ACL_CONNECTING_FAILURE:
            uictl.auth_start_flag = 0;            
            reconnect_device_id = app_bt_compare_openreconnect_addr((uint8_t*)addr);
            if(reconnect_device_id < BT_DEVICE_NUM)
                besui_bt_msg_put(OPENRECONNECTED_TIMEOUT_ENTER_PAIRMODE_EVENT, 0xff, reconnect_device_id);
            else
            {
                reconnect_device_id = app_bt_compare_reconnect_addr((uint8_t*)addr);
                if(reconnect_device_id < BT_DEVICE_NUM)
                    besui_bt_msg_put(RECONNECTED_TIMEOUT_ENTER_PAIRMODE_EVENT, 0xff, reconnect_device_id);
            }
            break;
        case IBRT_CONN_ACL_CONNECTED:
            uictl.auth_start_flag = 0;
#ifdef BESUI_PROMPT_ISSUE_EN
            prompt_issue_timer_onoff(true, 1000); //master
#endif
            break;
        case IBRT_CONN_ACL_AUTH_COMPLETE:
            uictl.auth_start_flag = 0;
            if(reason_code == 0x00)
            {
                besui_bt_msg_put(AUTH_SUCCESS_EVENT, 0xff, reconnect_device_id);
            }
            break;
        default:
            break;
    }
}
#endif

void app_ibrt_customif_on_mobile_acl_state_changed(const bt_bdaddr_t *addr, ibrt_mobile_conn_state_event *state, uint8_t reason_code)
{
    if (addr != NULL)
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui mobile acl state changed = %d reason 0x%x, addr:%02x:%02x:*:*:*:%02x",
            state->device_id, state->state.acl_state, reason_code, addr->address[0], addr->address[1], addr->address[5]);
    }
    else
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui mobile acl state changed = %d reason 0x%x, addr is NULL",
            state->device_id, state->state.acl_state, reason_code);
    }

#ifdef BESUI_BTMSG_EN
    besui_mobile_state_event(addr, state, reason_code);
#endif

#ifdef BT_DIP_SUPPORT
    bt_remver_t rem_ver;
#endif

    switch (state->state.acl_state)
    {
        case IBRT_CONN_ACL_DISCONNECTED:
            EARBUDS_TRACE(0, "[NTT_USER_SYNC] app_ibrt_customif_on_mobile_acl_state_changed IBRT_CONN_ACL_DISCONNECTED ");
#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
            ntt_test4b_handover_event(addr, false);
#endif
#if defined(SNDP_VAD_ENABLE)
            if (!app_ibrt_middleware_is_ui_slave())
                app_sensor_hub_sndp_mcu_request_vad_stop();
#endif

#ifdef GFPS_ENABLED
            gfps_link_disconnect_handler(SET_BT_ID(state->device_id), addr, reason_code);
#endif
            break;
        case IBRT_CONN_ACL_CONNECTING:
            break;
        case IBRT_CONN_ACL_CONNECTING_CANCELED:
            break;
        case IBRT_CONN_ACL_CONNECTING_FAILURE:
            break;
        case IBRT_CONN_ACL_CONNECTED:
        {
            ntt_mobile_acl_role_diag("ACL_CONNECTED", addr, state->device_id, reason_code);
        #ifdef BT_DIP_SUPPORT
            uint16_t mobile_conhandle = bts_bt_if_get_dev_acl_handle(addr);
            if(mobile_conhandle != 0 && mobile_conhandle != BT_INVALID_CONN_HANDLE)
            {
                rem_ver = btif_me_get_remote_version_by_handle(mobile_conhandle);
                if ((rem_ver.compid == 0xa) && (rem_ver.subvers == 0x2918)) {
                    EARBUDS_TRACE(0,"<Sony S313>: don't send dip request to avoid profile connection failure");
                } else {
                    app_dip_query_remote_info(state->device_id);
                }
            }
        #endif
#if defined(SNDP_VAD_ENABLE)
            if (!app_ibrt_middleware_is_ui_slave())
                app_sensor_hub_sndp_mcu_request_vad_start();
#endif

#ifdef GFPS_ENABLED
            gfps_link_connect_handler(SET_BT_ID(state->device_id), addr);
#endif

#ifdef FINDMY_ENABLED
            findmy_bt_connected_handler((bt_bdaddr_t *)addr);
#endif
        }
            break;
        case IBRT_CONN_ACL_PROFILES_CONNECTED:
        {
            ntt_mobile_acl_role_diag("PROFILES_CONNECTED", addr, state->device_id, reason_code);
            EARBUDS_TRACE(0,"[NTT_USER_SYNC] app_ibrt_customif_on_mobile_acl_state_changed IBRT_CONN_ACL_PROFILES_CONNECTED dev=%d",state->device_id);

        #ifdef IBRT
            if (!app_ibrt_middleware_is_ui_slave() && bts_tws_if_is_tws_link_connected())
            {
                bool ibrt_ok = bts_ibrt_if_is_ibrt_link_connected(addr);
                bool profile_ok = bts_ibrt_if_is_profile_exchanged(addr);
                EARBUDS_TRACE(3,"[NTT_PHONE_RECOVERY] dev=%d ibrt=%d profile=%d",state->device_id,ibrt_ok,profile_ok);

                /*
                * Step 1:
                * Phone ACL/Profile 已連上，
                * 但此 phone 尚未建立 IBRT/Snoop link。
                */
                if (!ibrt_ok)
                {
                    bool started = app_bt_ntt_request_ibrt_link(state->device_id);
                    EARBUDS_TRACE(2,"[NTT_PHONE_RECOVERY] request IBRT dev=%d result=%d",state->device_id,started);
                }
                /*
                * Step 2:
                * IBRT link 已存在，但 profile/mobile info
                * 尚未同步到 peer。
                */
                else if (!profile_ok)
                {
                    bool started = app_bt_ntt_restart_profile_exchange(state->device_id);
                    EARBUDS_TRACE(2,"[NTT_PHONE_RECOVERY] restart profile exchange dev=%d result=%d",state->device_id,started);
                }
            }
        #endif
        }
        break;
        case IBRT_CONN_ACL_AUTH_COMPLETE:
            ntt_mobile_acl_role_diag("AUTH_COMPLETE", addr, state->device_id, reason_code);
            EARBUDS_TRACE(0, "[NTT_USER_SYNC] app_ibrt_customif_on_mobile_acl_state_changed IBRT_CONN_ACL_AUTH_COMPLETE ");
#ifdef IBRT
            if (!app_ibrt_middleware_is_ui_slave())
            {
                DEBUG_INFO(0,
                    "[NTT_CASE_OPEN_RECONN] mobile ACL auth complete");

                if (out_of_case_reconnect)
                {
                    //ntt_tws_reconnect_after_mobile_profiles_ready_check();
                }
            }
#endif
            break;
        case IBRT_CONN_ACL_DISCONNECTING:
            break;
        case IBRT_CONN_ACL_UNKNOWN:
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_mobile_acl_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_mobile_acl_state_changed(addr, state, reason_code);
    }
}

void app_ibrt_customif_sco_state_changed(const bt_bdaddr_t *addr, ibrt_sco_conn_state_event *state, uint8_t reason_code)
{
    EARBUDS_TRACE(0,"custom_ui sco state changed = %d with reason 0x%x", state->state.sco_state, reason_code);

    switch (state->state.sco_state)
    {
        case IBRT_CONN_SCO_CONNECTED:
            break;
        case IBRT_CONN_SCO_DISCONNECTED:
            app_ibrt_if_sco_disconnect((uint8_t *)addr, reason_code);
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_sco_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_sco_state_changed(addr, state, reason_code);
    }
}

/*****************************************************************************
 Prototype    : app_ibrt_customif_on_tws_role_changed
 Description  : role state changed callabck
 Input        : bt_bdaddr_t *addr
                ibrt_conn_role_change_state state
                ibrt_role_e role
 Output       : None
 Return Value :
 Calls        :
 Called By    :

 History      :
 Date         : 2019/12/02
 Author       : bestechnic
 Modification : Created function

*****************************************************************************/
void app_ibrt_customif_on_tws_role_switch_status_ind(const bt_bdaddr_t *addr,ibrt_conn_role_change_state state,ibrt_role_e role)
{
    if(addr != NULL)
    {
        EARBUDS_TRACE(0,"custom_ui tws role switch changed = %d with role 0x%x addr: %02x:%02x:*:*:*:%02x",
            state, role, addr->address[0], addr->address[1], addr->address[5]);
    }
    else
    {
        EARBUDS_TRACE(0,"custom_ui tws role switch changed = %d with role 0x%x addr is NULL", state, role);
    }

    switch (state)
    {
        case IBRT_CONN_ROLE_SWAP_INITIATED: //this msg will be notified if initiate role switch
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
            ntt_handover_diag_event(0, (uint32_t)role);
#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
            ntt_test4b_handover_event(addr, false);
#endif
#endif
            break;
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
        case IBRT_CONN_ROLE_SWAP_PASSIVE:
            ntt_handover_diag_event(1, (uint32_t)role);
#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
            ntt_test4b_handover_event(addr, false);
#endif
            break;
        case IBRT_CONN_ROLE_SWAP_FAILED:
            ntt_handover_diag_event(5, (uint32_t)role);
#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
            ntt_test4b_handover_event(addr, false);
#endif
            break;
#endif
        case IBRT_CONN_ROLE_SWAP_COMPLETE: //role switch complete,both sides will receice this msg
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
            ntt_handover_diag_event(2, (uint32_t)role);
#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
            ntt_test4b_handover_event(addr, role == IBRT_MASTER);
#endif
#endif
            if (app_bt_audio_count_streaming_a2dp()) {
                if (role == IBRT_MASTER) {
                    bt_drv_reg_op_afh_assess_en(true);
                } else {
                    bt_drv_reg_op_afh_assess_en(false);
                }
            }
            break;
        case IBRT_CONN_ROLE_CHANGE_COMPLETE://nv role changed
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_tws_role_switch_status_ind) {
        ibrt_link_status_changed_client_cb->ibrt_tws_role_switch_status_ind(addr, state, role);
    }
}

void app_ibrt_customif_on_ibrt_state_changed(const bt_bdaddr_t *addr, ibrt_connection_state_event* state,ibrt_role_e role,uint8_t reason_code)
{
    if (addr != NULL)
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui ibrt state changed = %d with reason 0x%x role=%d addr: %02x:%02x:*:*:*:%02x",
            state->device_id, state->state.ibrt_state, reason_code,role,
            addr->address[0], addr->address[1], addr->address[5]);
    }
    else
    {
        EARBUDS_TRACE(0,"(d%x) custom_ui ibrt state changed = %d with reason 0x%x role=%d addr is NULL",
            state->device_id, state->state.ibrt_state, reason_code,role);
    }

    switch(state->state.ibrt_state)
    {
        case IBRT_CONN_IBRT_DISCONNECTED:
#if defined(IBRT) && defined(IBRT_UI) && defined(BT_A2DP_SUPPORT) && defined(BT_HFP_SUPPORT) && !defined(BQB_PTS_TEST)
            ntt_test4b_handover_event(addr, false);
#endif
            bts_ibrt_clear_profile_connect_protect(state->device_id, APP_IBRT_HFP_PROFILE_ID);
            bts_ibrt_clear_profile_connect_protect(state->device_id, APP_IBRT_A2DP_PROFILE_ID);
            bts_ibrt_clear_profile_connect_protect(state->device_id, APP_IBRT_AVRCP_PROFILE_ID);
            bts_ibrt_clear_profile_disconnect_protect(state->device_id, APP_IBRT_HFP_PROFILE_ID);
            bts_ibrt_clear_profile_disconnect_protect(state->device_id, APP_IBRT_A2DP_PROFILE_ID);
            bts_ibrt_clear_profile_disconnect_protect(state->device_id, APP_IBRT_AVRCP_PROFILE_ID);
#ifdef BESUI_PROMPT_ISSUE_EN
            prompt_set_flag(false);
#endif
            break;
        case IBRT_CONN_IBRT_CONNECTED:
        {
            ntt_mobile_acl_role_diag("IBRT_CONNECTED", addr, state->device_id, reason_code);
#if defined(IBRT) && defined(IBRT_UI) && !defined(BQB_PTS_TEST)
            ntt_handover_diag_event(6, (uint32_t)role);
#endif
            if (app_battery_is_measurement_valid())
            {
                uint8_t percent = app_battery_get_precise_percent();

                if (percent <= 100)
                {
                    EARBUDS_TRACE(2,"[BAT_SYNC][IBRT_CONNECTED] percent=%d role=%d",percent,role);
                    app_ibrt_customif_cmd_sync_battery_level(percent);
                }
            }
            else
            {
                EARBUDS_TRACE(0,"[BAT_SYNC][IBRT_CONNECTED] ADC not ready");
            }

            if (IBRT_SLAVE == role)
            {
        #ifdef BT_DIP_SUPPORT
                btif_dip_set_state(addr, DIP_CTRL_ST_IDLE);
        #endif
            }

            break;
        }
        case IBRT_CONN_IBRT_START_FAIL:
            break;
        case IBRT_CONN_IBRT_ACL_CONNECTED:
            EARBUDS_TRACE(0,"<<IBRT_CONN_IBRT_ACL_CONNECTED>>");
            //wired_uart_mobile_connected_get_box_battery();
            bts_ibrt_clear_profile_connect_protect(state->device_id, APP_IBRT_HFP_PROFILE_ID);
            bts_ibrt_clear_profile_connect_protect(state->device_id, APP_IBRT_A2DP_PROFILE_ID);
            bts_ibrt_clear_profile_connect_protect(state->device_id, APP_IBRT_AVRCP_PROFILE_ID);
            bts_ibrt_clear_profile_disconnect_protect(state->device_id, APP_IBRT_HFP_PROFILE_ID);
            bts_ibrt_clear_profile_disconnect_protect(state->device_id, APP_IBRT_A2DP_PROFILE_ID);
            bts_ibrt_clear_profile_disconnect_protect(state->device_id, APP_IBRT_AVRCP_PROFILE_ID);
#ifdef BESUI_PROMPT_ISSUE_EN
            prompt_issue_timer_onoff(true, 1000); //slave
#endif
            break;
        default:
            break;
    }
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_ibrt_state_changed) {
        ibrt_link_status_changed_client_cb->ibrt_ibrt_state_changed(addr, state, role, reason_code);
    }
}

void app_ibrt_customif_on_access_mode_changed(btif_accessible_mode_t newAccessibleMode)
{
    EARBUDS_TRACE(0,"Access mode changed to %d", newAccessibleMode);
    if (ibrt_link_status_changed_client_cb && ibrt_link_status_changed_client_cb->ibrt_access_mode_changed) {
        ibrt_link_status_changed_client_cb->ibrt_access_mode_changed(newAccessibleMode);
    }
#ifdef BESUI_TWS_EN
    if(newAccessibleMode == BTIF_BAM_GENERAL_ACCESSIBLE)
    {
        if(TWS_UI_UNKNOWN == app_ibrt_if_get_ui_role())
        {
            besui_bt_msg_put(BT_SINGLE_PAIRMODE, 0xff, 0);
        }
    }
#endif
}

bool app_ibrt_customif_incoming_conn_req_callback(const bt_bdaddr_t* addr)
{
    if (addr == NULL)
    {
        EARBUDS_TRACE(0,"custom_ui incoming_conn_req addr is NULL, reject");
        return false;
    }
    EARBUDS_TRACE(0,"custom_ui incoming_conn_req addr: %02x:%02x:*:*:*:%02x", addr->address[0], addr->address[1], addr->address[5]);
    if (ibrt_ext_conn_policy_client_cb && ibrt_ext_conn_policy_client_cb->accept_incoming_conn_req_hook) {
        return ibrt_ext_conn_policy_client_cb->accept_incoming_conn_req_hook(addr);
    }
    return true;
}

bool app_ibrt_customif_extra_incoming_conn_req_callback(const bt_bdaddr_t* incoming_addr, bt_bdaddr_t *steal_addr)
{
    if (incoming_addr == NULL)
    {
        EARBUDS_TRACE(0,"custom_ui incoming_conn_req addr is NULL, reject");
        return false;
    }
    EARBUDS_TRACE(0,"custom_ui extra_incoming_conn_req addr: %02x:%02x:*:*:*:%02x",
        incoming_addr->address[0], incoming_addr->address[1], incoming_addr->address[5]);
    if (ibrt_ext_conn_policy_client_cb && ibrt_ext_conn_policy_client_cb->accept_extra_incoming_conn_req_hook) {
        return ibrt_ext_conn_policy_client_cb->accept_extra_incoming_conn_req_hook(incoming_addr, steal_addr);
    }
    return true;
}

bool app_ibrt_customif_custom_disallow_reconnect_mob_callback(const bt_bdaddr_t* addr, const uint16_t active_event)
{
    bool ret = false;
    if (ibrt_ext_conn_policy_client_cb && ibrt_ext_conn_policy_client_cb->disallow_start_reconnect_mob_hook) {
        ret = ibrt_ext_conn_policy_client_cb->disallow_start_reconnect_mob_hook(addr, active_event);
    }
    EARBUDS_TRACE(0,"custom_ui reconnect dev addr: %02x:%02x:*:*:*:%02x, event:0x%02x, ret: %d",
        addr->address[0], addr->address[1], addr->address[5], active_event, ret);
#if defined(BESUI_RECONN_IOS_ISSUE)
    besui_ios_open_reconn_issue();
#endif
    return ret;
}

bool app_ibrt_customif_custom_disallow_reconnect_tws_callback(void)
{
    bool ret = false;
    if (ibrt_ext_conn_policy_client_cb && ibrt_ext_conn_policy_client_cb->disallow_start_reconnect_tws_hook) {
        ret = ibrt_ext_conn_policy_client_cb->disallow_start_reconnect_tws_hook();
    }
    EARBUDS_TRACE(0,"custom_ui reconnect tws: %d", ret);
    return ret;
}

bool app_ibrt_customif_disallow_tws_role_switch_callback()
{
    EARBUDS_TRACE(0,"custom_ui:tws role switch ext-policy");

    /*
     * So procedure may not working well when tws role switch happen, return
     * true to disallow tws role switch here.
     */
    if (ibrt_ext_conn_policy_client_cb && ibrt_ext_conn_policy_client_cb->disallow_tws_role_switch_hook) {
        return ibrt_ext_conn_policy_client_cb->disallow_tws_role_switch_hook();
    }
    return false;
}

/*****************************************************************************
 Prototype    : app_ibrt_customif_case_open_run_complete_callback
 Description  : called after case open event run complete
 Input        : None
 Output       : None
 Return Value :
 Calls        :
 Called By    :

 History      :
 Date         : 2019/12/02
 Author       : bestechnic
 Modification : Created function

*****************************************************************************/
void app_ibrt_customif_case_open_run_complete_callback()
{
    EARBUDS_TRACE(0,"custom_ui:case open run complete");
}

/*****************************************************************************
 Prototype    : app_ibrt_customif_case_close_run_complete_callback
 Description  : called after case close event run complete
 Input        : None
 Output       : None
 Return Value :
 Calls        :
 Called By    :

 History      :
 Date         : 2019/12/02
 Author       : bestechnic
 Modification : Created function

*****************************************************************************/
void app_ibrt_customif_case_close_run_complete_callback()
{
    EARBUDS_TRACE(0,"custom_ui:case close run complete");
}

/*****************************************************************************
 Prototype    : app_ibrt_customif_case_close_run_complete_callback
 Description  : notify mode_switch_manager exit earbud run complete
 Input        : None
 Output       : None
 Return Value :
 Calls        : None
 Called By    :

 History      :
 Date         : 2023/2/14
 Author       : bestechnic
 Modification : Created function
*****************************************************************************/
void app_ibrt_customif_exit_earbud_mode_run_complete_callback()
{
    EARBUDS_TRACE(0,"custom_ui:exit earbude mode run complete");
}

static void app_ibrt_customif_evt_run_complete_callback(app_ui_evt_t evt)
{
    switch (evt)
    {
        case APP_UI_EV_CASE_OPEN:
            app_ibrt_customif_case_open_run_complete_callback();
            break;
        case APP_UI_EV_CASE_CLOSE:
            app_ibrt_customif_case_close_run_complete_callback();
            break;
        case APP_UI_EV_EXIT_EARBUD_MODE:
            app_ibrt_customif_exit_earbud_mode_run_complete_callback();
            break;
        case APP_UI_EV_DESTROY_DEVICE:
#ifdef GFPS_ENABLED
            gfps_link_destory_handler();
#endif
            break;
        default:
            break;
    }
    if (ibrt_mgr_status_changed_client_cb && ibrt_mgr_status_changed_client_cb->ibrt_mgr_event_run_comp_hook) {
        ibrt_mgr_status_changed_client_cb->ibrt_mgr_event_run_comp_hook(evt);
    }
}

/*****************************************************************************
 Prototype    : app_ibrt_customif_switch_ui_role_run_complete_callback
 Description  : called after APP_UI_EV_USER_SWITCH2MASTER/APP_UI_EV_USER_SWITCH2SLAVE event run complete
 Input        : None
 Output       : None
 Return Value :
 Calls        :
 Called By    :

 History      :
 Date         : 2022/12/08
 Author       : bestechnic
 Modification : Created function

*****************************************************************************/
void app_ibrt_customif_switch_ui_role_run_complete_callback(TWS_UI_ROLE_E current_role, uint8_t errCode)
{
    if (!errCode)
    {
        EARBUDS_TRACE(0,
            "custom_ui:switch ibrt role to %d run complete",
            current_role);
    }
    else
    {
        EARBUDS_TRACE(0,
            "custom_ui:exist device doing ibrt role switch to %d failed",
            current_role);
    }

#ifdef IBRT
    if (!errCode && current_role == TWS_UI_SLAVE)
    {
        /* The old Master's physical baseline is still valid. Only retire
         * its now-unused peer cache and send one normal-format forced
         * sync to the new Master; no new periodic timer. */
        ntt_app_battery_peer_link_lost();
        if (app_battery_is_measurement_valid())
        {
            uint8_t percent = app_battery_get_precise_percent();
            if (percent <= 100)
                app_ibrt_customif_cmd_sync_battery_level_force(percent);
        }
    }
    if (g_ntt_inbox_role_pending)
    {
        EARBUDS_TRACE(2, "[NTT_INBOX_ROLE][TEST24C] completion role=%d err=%d", current_role, errCode);
        g_ntt_inbox_role_pending = false;
        if (errCode &&
            ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE &&
            ntt_case_state_get_peer() == NTT_CASE_STATE_OUT_CASE)
        {
            g_ntt_case_close_wait_poweroff = false;
            ntt_inbox_role_schedule_retry();
        }
        else
        {
            ntt_inbox_role_stop();
        }
    }
    if (g_ntt_case_close_wait_poweroff)
    {
        EARBUDS_TRACE(2,
            "[ROLE_SWITCH][CASE_CLOSE] complete role=%d err=%d",
            current_role,
            errCode);

        if (!errCode)
        {
            if (current_role == TWS_UI_SLAVE)
            {
                EARBUDS_TRACE(0,
                    "[ROLE_SWITCH][CASE_CLOSE] old master switched to slave, wait timer shutdown");

                g_ntt_case_close_wait_poweroff = false;
            }
            else if (current_role == TWS_UI_MASTER)
            {
                EARBUDS_TRACE(0,
                    "[ROLE_SWITCH][CASE_CLOSE] new master ready");
            }
        }
        else
        {
            EARBUDS_TRACE(0,
                "[ROLE_SWITCH][CASE_CLOSE] role switch failed");

            g_ntt_case_close_wait_poweroff = false;
        }
    }
#endif

    if (ibrt_mgr_status_changed_client_cb &&
        ibrt_mgr_status_changed_client_cb->ibrt_mgr_tws_role_switch_comp_hook)
    {
        ibrt_mgr_status_changed_client_cb->ibrt_mgr_tws_role_switch_comp_hook(
            current_role,
            errCode);
    }
}

void app_ibrt_customif_peer_box_state_update_callback(bud_box_state box_state)
{
#ifdef BESUI_TWS_EN
    user_set_peer_box_sta(box_state);
#endif
    EARBUDS_TRACE(0,"custom_ui:peer box state update=%s", app_ui_box_state_to_string(box_state));

    if (box_state == IBRT_IN_BOX_OPEN)
    {
        if (app_battery_is_measurement_valid())
        {
            uint8_t local_percent = app_battery_get_precise_percent();

            if (local_percent <= 100)
            {
                EARBUDS_TRACE(1,"[BAT_SYNC][BOX_OPEN] percent=%d",local_percent);
                app_ibrt_customif_cmd_sync_battery_level_force(local_percent);
            }
        }
    }

    if (ibrt_mgr_status_changed_client_cb && ibrt_mgr_status_changed_client_cb->peer_box_state_update_hook) {
        ibrt_mgr_status_changed_client_cb->peer_box_state_update_hook(box_state);
    }
}

void app_ibrt_customif_pre_handle_box_event_callback(app_ui_evt_t box_evt)
{
    EARBUDS_TRACE(0,"custom_ui:pre handle event=%s", app_ui_event_to_string(box_evt));
    if (ibrt_mgr_status_changed_client_cb && ibrt_mgr_status_changed_client_cb->pre_handle_box_event_hook) {
        ibrt_mgr_status_changed_client_cb->pre_handle_box_event_hook(box_evt);
    }
}

/*
* custom reconfig bd_addr
*/
void app_ibrt_customif_ui_reconfig_bd_addr(bt_bdaddr_t local_addr, bt_bdaddr_t peer_addr, ibrt_role_e nv_role)
{
    ibrt_ctrl_t *p_ibrt_ctrl = app_tws_ibrt_get_bt_ctrl_ctx();

    p_ibrt_ctrl->local_addr = local_addr;
    p_ibrt_ctrl->peer_addr  = peer_addr;
    p_ibrt_ctrl->nv_role    = nv_role;

    if (!p_ibrt_ctrl->is_ibrt_search_ui)
    {
        if (IBRT_MASTER == p_ibrt_ctrl->nv_role)
        {
            p_ibrt_ctrl->peer_addr = local_addr;
            btif_me_set_bt_address(p_ibrt_ctrl->local_addr.address);
        }
        else if (IBRT_SLAVE == p_ibrt_ctrl->nv_role)
        {
            p_ibrt_ctrl->local_addr = peer_addr;
            btif_me_set_bt_address(p_ibrt_ctrl->local_addr.address);
        }
        else
        {
            ASSERT(0, "%s nv_role error", __func__);
        }
    }
}

/*custom can block connect mobile if needed*/
bool app_ibrt_customif_connect_mobile_needed_ind(void)
{
    return true;
}

uint32_t app_ibrt_customif_set_profile_delaytime_on_spp_connect(const uint8_t *uuid_data_ptr, uint8_t uuid_len)
{
    // While spp connect and no basic profile established, this func will be called.
    // Add custom implementation here, if you need to make peer buds connects to the spp as soon as possible,
    // just return a none-zero value. For example, "return 1" will be the fastest.
    // return t : wait t ms to start profile exchange
    // return 0 : will not change the process of "profile exchange"
    EARBUDS_TRACE(0,"spp_uuid len=%d bytes, uuid:", uuid_len);
    EARBUDS_DUMP8("0x%x ", uuid_data_ptr, uuid_len);

    return 0;
}

WEAK void app_ibrt_customif_ui_update_mgr_config(app_ui_config_t* pConfig)
{

}

#ifdef IS_REGISTER_TWP_TEST_FUNCTION
static void app_ibrt_customif_ui_link_loss_universal_info_handle_test(ANALYSISING_INFO_TYPE info_type, uint16_t conn_hdl, uint8_t* info, uint8_t info_len)
{
    EARBUDS_TRACE(0,"Link loss universal info received: type=%d", info_type);
    tws_ibrt_link_loss_universal_info_t *univ_info = (tws_ibrt_link_loss_universal_info_t*)info;
    EARBUDS_TRACE(0,"conn_hdl=0x%x       num_conns=0x%x      link_role=%d", univ_info->conn_hdl, univ_info->num_conn_role.num_conns, univ_info->num_conn_role.link_role);
    EARBUDS_TRACE(0,"LST_RSSI=%d         LSR_RSSI=%d       LS_clk=0x%x", univ_info->LST_RSSI, univ_info->LSR_RSSI, univ_info->LS_clk);
    EARBUDS_TRACE(0,"AFH_state=0x%x AFH_MAP:", univ_info->AFH_state);
    EARBUDS_DUMP8("%02x ", univ_info->AFH_MAP, BT_LINK_LOSS_AFH_MAP_LEN);
    EARBUDS_TRACE(0,"super_tmot=0x%x     sniff_mode=0x%x     sniff_offset=0x%x", univ_info->super_tmot, univ_info->sniff_mode, univ_info->sniff_offset);
    EARBUDS_TRACE(0,"super_interval=0x%x sniff_atmt=%0xx     sniff_tmot=0x%x", univ_info->sniff_interval, univ_info->sniff_atmt, univ_info->sniff_tmot);
    EARBUDS_TRACE(0,"sub_latency=0x%x    sub_min_Rmt_to=0x%x sub_min_Lcl_to=0x%x", univ_info->sub_latency, univ_info->sub_min_Rmt_to, univ_info->sub_min_Lcl_to);
    EARBUDS_TRACE(0,"lsto_tx_info:       type=%d BR_EDR=%d BB_flow_stop=%d l2cap_stop_flag=%d",
            univ_info->lsto_tx_info.lsto_tx_type, univ_info->lsto_tx_info.lsto_tx_br_edr, univ_info->lsto_tx_info.lsto_tx_BB_flow_stop, univ_info->lsto_tx_info.lsto_tx_l2cap_flow_stop);
    EARBUDS_TRACE(0,"lsto_tx_pwr=%d      lsto_tx_lmp=0x%x    lsto_tx_retr_tx=0x%x", univ_info->lsto_tx_pwr, univ_info->lsto_tx_lmp, univ_info->lsto_tx_retr_tx);
    EARBUDS_TRACE(0,"lsto_rx_info:       type=%d BR_EDR=%d BB_flow_stop=%d l2cap_stop_flag=%d",
            univ_info->lsto_rx_info.lsto_rx_type, univ_info->lsto_rx_info.lsto_rx_br_edr, univ_info->lsto_rx_info.lsto_rx_BB_flow_stop, univ_info->lsto_rx_info.lsto_rx_l2cap_flow_stop);
    EARBUDS_TRACE(0,"lsto_rx_lmp=%x      lsto_op_tmot=%x", univ_info->lsto_rx_lmp, univ_info->lmp_op_tmot);
    for (int i = 0;i < BT_NETWORK_TOPOLOGY_MAX_ACTIVE_CONN_NUM;i++)
    {
        EARBUDS_TRACE(0,"conn%d: net_topo_info: handle=0x%x role=%d", i, univ_info->net_topo_info.nt_conn_hdl[i], univ_info->net_topo_info.nt_role[i]);
    }
    EARBUDS_DUMP8("%02x ", &(univ_info->net_topo_info), 21);
}

static void app_ibrt_customif_ui_link_loss_clock_info_handle_test(ANALYSISING_INFO_TYPE info_type, uint16_t conn_hdl, uint8_t* info, uint8_t info_len)
{
    EARBUDS_TRACE(0,"Link loss clock info received: type=%d", info_type);
    tws_ibrt_link_loss_clock_info_t *clock_info = (tws_ibrt_link_loss_clock_info_t*)info;
    EARBUDS_TRACE(0,"conn_hdl:0x%x nmu_no_sync_anchor=0x%x", conn_hdl, clock_info->nmu_no_sync_anchor);
    EARBUDS_TRACE(0,"Number of Clock:%d", BT_LINK_LOSS_RX_CLOCK_INFO_SIZE);
    for (int i = 0;i < BT_LINK_LOSS_RX_CLOCK_INFO_SIZE;i++)
    {
        EARBUDS_TRACE(0,"Piconet RX/TX Clock#%d: 0x%x(ch:%d)", i, clock_info->Rx_clk[i], clock_info->rf_channel_num[i]);
    }
}

static void app_ibrt_customif_ui_a2dp_sink_info_handle_test(ANALYSISING_INFO_TYPE info_type, uint16_t conn_hdl, uint8_t* info, uint8_t info_len)
{
    EARBUDS_TRACE(0,"A2DP sink info received: type=%d", info_type);
    tws_ibrt_a2dp_sink_info_t *a2dp_sink_info = (tws_ibrt_a2dp_sink_info_t*)info;
    EARBUDS_TRACE(0,"conn_hdl=0x%x      retran_cnt=0x%x  ant_gt=0x%x", a2dp_sink_info->conn_hdl, a2dp_sink_info->retran_cnt, a2dp_sink_info->ant_gt);
    EARBUDS_TRACE(0,"hec_cnt=0x%x       crc_cnt=0x%x     st_cnt=0x%x", a2dp_sink_info->hec_cnt, a2dp_sink_info->crc_cnt, a2dp_sink_info->sync_tmot_cnt);
    EARBUDS_TRACE(0,"lmp_tx_cnt=%x      pull_tx_cnt=0x%x null_tx_cnt=0x%x", a2dp_sink_info->lmp_tx_cnt, a2dp_sink_info->pull_tx_cnt, a2dp_sink_info->null_tx_cnt);
    EARBUDS_TRACE(0,"lmp_rx_cnt=%x      pull_rx_cnt=0x%x null_rx_cnt=0x%x", a2dp_sink_info->lmp_rx_cnt, a2dp_sink_info->pull_rx_cnt, a2dp_sink_info->null_rx_cnt);
    EARBUDS_TRACE(0,"last_txpwr=%d      last_rssi=%d   last_channel=0x%x", a2dp_sink_info->last_txpwr, a2dp_sink_info->last_rssi, a2dp_sink_info->last_channel);
    EARBUDS_TRACE(0,"last_pic_clk=%x    last_jitter_buf_cnt=0x%x", a2dp_sink_info->last_pic_clk, a2dp_sink_info->last_jitter_buf_cnt);
    EARBUDS_TRACE(0,"pre_txpwr=%d       pre_rssi=%d    pre_channel=0x%x", a2dp_sink_info->pre_txpwr, a2dp_sink_info->pre_rssi, a2dp_sink_info->pre_channel);
    EARBUDS_TRACE(0,"pre_pic_clk=%x     pre_jitter_buf_cnt=0x%x", a2dp_sink_info->pre_pic_clk, a2dp_sink_info->pre_jitter_buf_cnt);
}
#endif

static APP_IBRT_IF_LINK_STATUS_CHANGED_CALLBACK link_status_cbs = {
    .ibrt_global_state_changed          = app_ibrt_customif_global_state_callback,
    .ibrt_a2dp_state_changed            = app_ibrt_customif_a2dp_callback,
    .ibrt_hfp_state_changed             = app_ibrt_customif_hfp_callback,
    .ibrt_avrcp_state_changed           = app_ibrt_customif_avrcp_callback,
    .ibrt_tws_pairing_changed           = app_ibrt_customif_tws_on_paring_state_changed,
    .ibrt_tws_acl_state_changed         = app_ibrt_customif_tws_on_acl_state_changed,
    .ibrt_mobile_acl_state_changed      = app_ibrt_customif_on_mobile_acl_state_changed,
    .ibrt_sco_state_changed             = app_ibrt_customif_sco_state_changed,
    .ibrt_tws_role_switch_status_ind    = app_ibrt_customif_on_tws_role_switch_status_ind,
    .ibrt_ibrt_state_changed            = app_ibrt_customif_on_ibrt_state_changed,
    .ibrt_access_mode_changed           = app_ibrt_customif_on_access_mode_changed,
};

static ibrt_mgr_status_changed_cb_t mgr_status_cbs = {
    .ibrt_mgr_event_run_comp_hook           = app_ibrt_customif_evt_run_complete_callback,
    .ibrt_mgr_pairing_mode_entry_hook       = app_ibrt_customif_pairing_mode_entry,
    .ibrt_mgr_pairing_mode_exit_hook        = app_ibrt_customif_pairing_mode_exit,
    .ibrt_mgr_pairing_mode_timeout_pre_hook = app_ibrt_customif_pairing_mode_timeout_pre_callback,
    .ibrt_mgr_pairing_mode_timeout_post_hook= app_ibrt_customif_pairing_mode_timeout_post_callback,
    .ibrt_mgr_tws_role_switch_comp_hook     = app_ibrt_customif_switch_ui_role_run_complete_callback,
    .peer_box_state_update_hook             = app_ibrt_customif_peer_box_state_update_callback,
    .pre_handle_box_event_hook              = app_ibrt_customif_pre_handle_box_event_callback,
};

static ibrt_ext_conn_policy_cb_t conn_policy_cbs = {
    .accept_incoming_conn_req_hook      = app_ibrt_customif_incoming_conn_req_callback,
    .accept_extra_incoming_conn_req_hook= app_ibrt_customif_extra_incoming_conn_req_callback,
    .disallow_start_reconnect_mob_hook  = app_ibrt_customif_custom_disallow_reconnect_mob_callback,
    .disallow_start_reconnect_tws_hook  = app_ibrt_customif_custom_disallow_reconnect_tws_callback,
    .disallow_tws_role_switch_hook      = app_ibrt_customif_disallow_tws_role_switch_callback,
};

#if BLE_AUDIO_ENABLED
static void app_ble_aud_adv_state_changed(AOB_ADV_STATE_T state, uint8_t err_code)
{
    EARBUDS_TRACE(0,"custom_ui:leaudio adv state changed = %d", state);
    switch (state)
    {
        case AOB_ADV_START:
            break;
        case AOB_ADV_STOP:
            break;
        case AOB_ADV_FAILED:
            break;
        default:
            break;
    }
}

static void app_ble_aud_mob_acl_state_changed(uint8_t conidx, const ble_bdaddr_t* addr, AOB_ACL_STATE_T state, uint8_t errCode)
{
    EARBUDS_TRACE(0,"custom_ui:d(%d) le mobile acl state changed = %d, errCode = %d", conidx, state, errCode);
    static bool first_bond = true;

    switch (state)
    {
        case AOB_ACL_DISCONNECTED:
            first_bond = true;
            break;
        case AOB_ACL_CONNECTING:
            break;
        case AOB_ACL_FAILED:
           break;
        case AOB_ACL_CONNECTED:
            break;
        /* report bond success after encrypt success, so will not report encrypt success later */
        case AOB_ACL_BOND_SUCCESS:
            break;
        case AOB_ACL_BOND_FAILURE:
            break;
        case AOB_ACL_ENCRYPT:
            break;
        case AOB_ACL_ATTR_BOND:
            if (first_bond) {
                EARBUDS_TRACE(0,"LE AUDIO ATTR BOND!!!");
                first_bond = false;
                app_ui_keep_only_the_leaudio_device(conidx);
            }
            break;
        case AOB_ACL_DISCONNECTING:
            break;
    }
}

static void app_ble_aud_vol_changed_cb(uint8_t con_lid, uint8_t volume, uint8_t mute)
{

}

static void app_ble_aud_vocs_offset_changed_cb(int16_t offset, uint8_t output_lid)
{

}

static void app_ble_aud_vocs_bond_data_changed_cb(uint8_t output_lid, uint8_t cli_cfg_bf)
{

}

static void app_ble_aud_media_track_change_cb(uint8_t con_lid)
{

}

static void app_ble_aud_media_stream_status_change_cb(uint8_t con_lid, uint8_t ase_lid, AOB_MGR_STREAM_STATE_E state)
{

}

static void app_ble_aud_media_playback_status_change_cb(uint8_t con_lid, AOB_MGR_PLAYBACK_STATE_E state)
{
    EARBUDS_TRACE(0,"custom_ui:d(%d) media_pb_status_changed= %d",con_lid,state);

    switch (state)
    {
       case AOB_MGR_PLAYBACK_STATE_INACTIVE:
          break;
       case AOB_MGR_PLAYBACK_STATE_PLAYING:
          break;
       case AOB_MGR_PLAYBACK_STATE_PAUSED:
          break;
       case AOB_MGR_PLAYBACK_STATE_SEEKING:
         break;
       default:
        break;
    }
}

static void app_ble_aud_media_mic_state_cb(uint8_t mute)
{


}

static void app_ble_aud_media_iso_link_quality_cb(AOB_ISO_LINK_QUALITY_INFO_T *param)
{

}

static void app_ble_aud_media_pacs_cccd_written_cb(uint8_t con_lid)
{

}

static void app_ble_aud_call_state_change_cb(uint8_t con_lid, void *param)
{
    AOB_SINGLE_CALL_INFO_T * call_state_changed = (AOB_SINGLE_CALL_INFO_T*)param;

    EARBUDS_TRACE(0,"custom_ui:d(%d) call_state_changed = %d",con_lid,call_state_changed->state);

    switch (call_state_changed->state)
    {
        case AOB_CALL_STATE_INCOMING:
            break;
        case AOB_CALL_STATE_DIALING:
            break;
        case AOB_CALL_STATE_ALERTING:
            break;
        case AOB_CALL_STATE_ACTIVE:
            break;
        case AOB_CALL_STATE_LOCAL_HELD:
            break;
        case AOB_CALL_STATE_REMOTE_HELD:
            break;
        case AOB_CALL_STATE_LOCAL_AND_REMOTE_HELD:
            break;
        case AOB_CALL_STATE_IDLE:
            break;
        default:
            break;

    }

}

static void app_ble_aud_call_srv_signal_strength_value_ind_cb(uint8_t con_lid, uint8_t value)
{

}

static void app_ble_aud_call_status_flags_ind_cb(uint8_t con_lid, bool inband_ring, bool silent_mode)
{

}

static void app_ble_aud_call_ccp_opt_supported_opcode_ind_cb(uint8_t con_lid, bool local_hold_op_supported, bool join_op_supported)
{

}

static void app_ble_aud_call_terminate_reason_ind_cb(uint8_t con_lid, uint8_t call_id, uint8_t reason)
{


}

static void app_ble_aud_call_incoming_number_inf_ind_cb(uint8_t con_lid, uint8_t url_len, uint8_t *url)
{

}

static void app_ble_aud_aob_call_svc_changed_ind_cb(uint8_t con_lid)
{

}

static void app_ble_aud_call_action_result_ind_cb(uint8_t con_lid, void *param)
{

}

const static bts_ble_audio_event_cb_t custom_ui_le_audio_event_cb = {
    .ble_audio_adv_state_changed  = app_ble_aud_adv_state_changed,
    .mob_acl_state_changed = app_ble_aud_mob_acl_state_changed,
    .vol_changed_cb = app_ble_aud_vol_changed_cb,
    .vocs_offset_changed_cb = app_ble_aud_vocs_offset_changed_cb,
    .vocs_bond_data_changed_cb = app_ble_aud_vocs_bond_data_changed_cb,
    .media_track_change_cb = app_ble_aud_media_track_change_cb,
    .media_stream_status_change_cb = app_ble_aud_media_stream_status_change_cb,
    .media_playback_status_change_cb = app_ble_aud_media_playback_status_change_cb,
    .media_mic_state_cb = app_ble_aud_media_mic_state_cb,
    .media_iso_link_quality_cb = app_ble_aud_media_iso_link_quality_cb,
    .media_pacs_cccd_written_cb = app_ble_aud_media_pacs_cccd_written_cb,
    .call_state_change_cb = app_ble_aud_call_state_change_cb,
    .call_srv_signal_strength_value_ind_cb = app_ble_aud_call_srv_signal_strength_value_ind_cb,
    .call_status_flags_ind_cb = app_ble_aud_call_status_flags_ind_cb,
    .call_ccp_opt_supported_opcode_ind_cb = app_ble_aud_call_ccp_opt_supported_opcode_ind_cb,
    .call_terminate_reason_ind_cb = app_ble_aud_call_terminate_reason_ind_cb,
    .call_incoming_number_inf_ind_cb = app_ble_aud_call_incoming_number_inf_ind_cb,
    .call_svc_changed_ind_cb = app_ble_aud_aob_call_svc_changed_ind_cb,
    .call_action_result_ind_cb = app_ble_aud_call_action_result_ind_cb,
};

#endif /* #if BLE_AUDIO_ENABLED  */

int app_ibrt_customif_ui_start(void)
{
    app_ui_config_t config;

    // zero init the config
    memset(&config, 0, sizeof(app_ui_config_t));

    //freeman mode config, default should be false
#ifdef FREEMAN_ENABLED_STERO
    config.freeman_enable                           = true;
#else
    config.freeman_enable                           = false;
#endif

    //enable sdk lea adv strategy, default should be true
    config.sdk_lea_adv_enable                       = true;

    //pairing mode timeout value config
    config.pairing_timeout_value                    = IBRT_UI_DISABLE_BT_SCAN_TIMEOUT;

    //SDK pairing enable, the default should be true
    config.sdk_pairing_enable                       = true;

    //passive enter pairing when no mobile record, the default should be false
#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
    config.enter_pairing_on_empty_record            = false;
#else
    config.enter_pairing_on_empty_record            = false;
#endif

    //passive enter pairing when reconnect failed, the default should be false
#ifdef FREEMAN_ENABLED_STERO
    config.enter_pairing_on_reconnect_mobile_failed = false;
#else
#ifdef BESUI_TWS_EN
    config.enter_pairing_on_reconnect_mobile_failed = false;
#else
    config.enter_pairing_on_reconnect_mobile_failed = false;
#endif
#endif

    //passive enter pairing when mobile disconnect, the default should be false
#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
    config.enter_pairing_on_mobile_disconnect       = false;
#else
    config.enter_pairing_on_mobile_disconnect       = false;
#endif

    //exit pairing when peer close, the default should be true
#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
    config.exit_pairing_on_peer_close               = false;
#else
    config.exit_pairing_on_peer_close               = true;
#endif

    //exit pairing when a2dp or hfp streaming, the default should be true
    config.exit_pairing_on_streaming                = true;

    //disconnect remote devices when entering pairing mode actively
    config.paring_with_disc_mob_num                 = IBRT_PAIRING_DISC_NONE;

    //disconnect remote le devices when entering pairing mode actively
    config.paring_with_disc_le_mob_num              = IBRT_PAIRING_DISC_NONE;

    //disconnect SCO or not when accepting phone connection in pairing mode
    config.pairing_with_disc_hf_cfg                 = IBRT_PAIRING_DISC_NONE;

    //pause current music when entering pairing mode
    config.pairing_with_pause_music                 = true;

    //not start ibrt in pairing mode, the default should be false
    config.pairing_without_start_ibrt               = false;

    //set nv master to tws master for lea connection
    config.pairing_with_set_nv_master_as_master     = false;

    //accept new dev only in pairing state
    config.accept_new_dev_only_in_pairing           = false;

    //disconnect tws immediately when single bud closed in box
    config.disc_tws_imm_on_single_bud_closed        = false;

    //do tws switch when RSII value change, default should be true
    config.tws_switch_according_to_rssi_value       = false;

    //do tws switch when RSII value change, timer threshold
    config.role_switch_timer_threshold                    = IBRT_UI_ROLE_SWITCH_TIME_THRESHOLD;

    //do tws switch when rssi value change over threshold
    config.rssi_threshold                                 = IBRT_UI_ROLE_SWITCH_THRESHOLD_WITH_RSSI;

    //close box delay disconnect tws timeout
    config.close_box_delay_tws_disc_timeout               = 0;

    //close box debounce time config
    config.close_box_event_wait_response_timeout          = IBRT_UI_CLOSE_BOX_EVENT_WAIT_RESPONSE_TIMEOUT;

    //wait time before launch reconnect event
    config.reconnect_mobile_wait_response_timeout         = IBRT_UI_RECONNECT_MOBILE_WAIT_RESPONSE_TIMEOUT;

    //reconnect event internal config wait timer when tws disconnect
    config.reconnect_wait_ready_timeout                   = IBRT_UI_MOBILE_RECONNECT_WAIT_READY_TIMEOUT;//inquiry scan enable timeout when enter paring

    config.tws_conn_failed_wait_time                      = TWS_CONN_FAILED_WAIT_TIME;

    config.reconnect_mobile_wait_ready_timeout            = IBRT_UI_MOBILE_RECONNECT_WAIT_READY_TIMEOUT;
    config.reconnect_tws_wait_ready_timeout               = IBRT_UI_TWS_RECONNECT_WAIT_READY_TIMEOUT;
    config.reconnect_ibrt_wait_response_timeout           = IBRT_UI_RECONNECT_IBRT_WAIT_RESPONSE_TIMEOUT;
    config.nv_master_reconnect_tws_wait_response_timeout  = IBRT_UI_NV_MASTER_RECONNECT_TWS_WAIT_RESPONSE_TIMEOUT;
    config.nv_slave_reconnect_tws_wait_response_timeout   = IBRT_UI_NV_SLAVE_RECONNECT_TWS_WAIT_RESPONSE_TIMEOUT;

    config.check_plugin_excute_closedbox_event            = true;
    config.ibrt_with_ai                                   = false;
    config.giveup_reconn_when_peer_unpaired               = false;

    //if tws&mobile disc, reconnect tws first until tws connected then reconn mobile
    config.delay_reconn_mob_until_tws_connected           = false;

    config.delay_reconn_mob_max_times                     = IBRT_UI_DELAY_RECONN_MOBILE_MAX_TIMES;

    //open box reconnect mobile times config
    config.open_reconnect_mobile_max_times                = IBRT_UI_OPEN_RECONNECT_MOBILE_MAX_TIMES;

    //open box reconnect tws times config
    config.open_reconnect_tws_max_times                   = IBRT_UI_OPEN_RECONNECT_TWS_MAX_TIMES;

    //connection timeout reconnect mobile times config
    config.reconnect_mobile_max_times                     = IBRT_UI_RECONNECT_MOBILE_MAX_TIMES;

    //connection timeout reconnect tws times config
    config.reconnect_tws_max_times                        = IBRT_UI_RECONNECT_TWS_MAX_TIMES;

    //connection timeout reconnect ibrt times config
    config.reconnect_ibrt_max_times                       = IBRT_UI_RECONNECT_IBRT_MAX_TIMES;

    //controller basband monitor
    config.lowlayer_monitor_enable                        = true;
    config.llmonitor_report_format                        = REP_FORMAT_PACKET;
    config.llmonitor_report_count                         = 1000;
  //  config.llmonitor_report_format                      = REP_FORMAT_TIME;
  //  config.llmonitor_report_count                       = 1600;////625us uint

    config.mobile_page_timeout                            = IBRT_MOBILE_PAGE_TIMEOUT;
    //tws connection supervision timeout
    config.tws_connection_timeout                         = IBRT_UI_TWS_CONNECTION_TIMEOUT;

    config.rx_seq_error_timeout                           = IBRT_UI_RX_SEQ_ERROR_TIMEOUT;
    config.rx_seq_error_threshold                         = IBRT_UI_RX_SEQ_ERROR_THRESHOLD;
    config.rx_seq_recover_wait_timeout                    = IBRT_UI_RX_SEQ_ERROR_RECOVER_TIMEOUT;

    config.rssi_monitor_timeout                           = IBRT_UI_RSSI_MONITOR_TIMEOUT;

    config.radical_scan_interval_nv_slave                 = IBRT_UI_RADICAL_SAN_INTERVAL_NV_SLAVE;
    config.radical_scan_interval_nv_master                = IBRT_UI_RADICAL_SAN_INTERVAL_NV_MASTER;

    config.scan_interval_in_sco_tws_disconnected          = IBRT_UI_SCAN_INTERVAL_IN_SCO_TWS_DISCONNECTED;
    config.scan_window_in_sco_tws_disconnected            = IBRT_UI_SCAN_WINDOW_IN_SCO_TWS_DISCONNECTED;

    config.scan_interval_in_sco_tws_connected             = IBRT_UI_SCAN_INTERVAL_IN_SCO_TWS_CONNECTED;
    config.scan_window_in_sco_tws_connected               = IBRT_UI_SCAN_WINDOW_IN_SCO_TWS_CONNECTED;

    config.scan_interval_in_a2dp_tws_disconnected         = IBRT_UI_SCAN_INTERVAL_IN_A2DP_TWS_DISCONNECTED;
    config.scan_window_in_a2dp_tws_disconnected           = IBRT_UI_SCAN_WINDOW_IN_A2DP_TWS_DISCONNECTED;

    config.scan_interval_in_a2dp_tws_connected            = IBRT_UI_SCAN_INTERVAL_IN_A2DP_TWS_CONNECTED;
    config.scan_window_in_a2dp_tws_connected              = IBRT_UI_SCAN_WINDOW_IN_A2DP_TWS_CONNECTED;

    config.connect_no_03_timeout                          = CONNECT_NO_03_TIMEOUT;
    config.disconnect_no_05_timeout                       = DISCONNECT_NO_05_TIMEOUT;

    config.tws_switch_tx_data_protect                     = true;

    config.tws_cmd_send_timeout                           = IBRT_UI_TWS_CMD_SEND_TIMEOUT;
    config.tws_cmd_send_counter_threshold                 = IBRT_UI_TWS_COUNTER_THRESHOLD;

    config.profile_concurrency_supported                  = true;

    config.audio_sync_mismatch_resume_version             = 2;

#ifdef APP_MULTIPOINT_ONOFF_EN 
    config.support_steal_connection                       = false;
#else
    config.support_steal_connection                       = true;
#endif
    config.support_steal_connection_in_sco                = false;
    config.support_steal_connection_in_a2dp_steaming      = true;
    config.steal_audio_inactive_device                    = false;

    config.allow_sniff_in_sco                             = false;

    config.always_interlaced_scan                         = true;

    config.disallow_reconnect_bt_device_in_streaming_state = true;

    config.disallow_reconnect_tws_in_streaming_state      = true;

    config.open_without_auto_reconnect                    = false;

    config.without_reconnect_if_remote_driving_disc       = false;
#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
    config.without_reconnect_when_fetch_out_wear_up       = true;
#else
    config.without_reconnect_when_fetch_out_wear_up       = false;
#endif

    config.disallow_rs_by_box_state                       = false;

    config.only_rs_when_sco_active                        = true;

    config.reject_same_cod_device_conn_req                = false;

#ifdef IBRT_UI_MASTER_ON_TWS_DISCONNECTED
    config.is_changed_to_ui_master_on_tws_disconnected    = true;
#else
    config.is_changed_to_ui_master_on_tws_disconnected    = false;
#endif

    config.connected_max_device_num_allow_new_connect     = true;

    config.lea_connected_allow_new_connect                = true;

    config.dev_idle_allow_nonsupport_stay_connected       = true;

    app_ibrt_customif_ui_update_mgr_config(&config);
    app_ui_register_link_status_callback(&link_status_cbs);
    app_ui_register_mgr_status_callback(&mgr_status_cbs);
    app_ui_register_ext_conn_policy_callback(&conn_policy_cbs);
#if BLE_AUDIO_ENABLED
    bts_lea_register_audio_event_callback(&custom_ui_le_audio_event_cb);
#endif
    app_ibrt_if_register_vender_handler_ind(app_ibrt_customif_ui_vender_event_handler_ind);

#ifdef IS_REGISTER_TWP_TEST_FUNCTION
    app_ibrt_if_register_link_loss_universal_info_received_cb(app_ibrt_customif_ui_link_loss_universal_info_handle_test);
    app_ibrt_if_register_link_loss_clock_info_received_cb(app_ibrt_customif_ui_link_loss_clock_info_handle_test);
    app_ibrt_if_register_a2dp_sink_info_received_cb(app_ibrt_customif_ui_a2dp_sink_info_handle_test);
#endif
    bts_core_register_tws_ui_role_update_handle(app_ibrt_customif_tws_ui_role_updated);
    app_ibrt_if_config(&config);

#ifdef BT_ALWAYS_IN_DISCOVERABLE_MODE
    btif_me_configure_keeping_both_scan(true);
#endif

    app_spp_is_connected_register(app_ibrt_customif_set_profile_delaytime_on_spp_connect);

    return 0;
}
#endif // IBRT_UI

void app_ibrt_customif_tws_ui_role_updated(uint8_t newRole)
{
    static uint8_t last_tws_ui_role = TWS_UI_UNKNOWN;

    app_ibrt_middleware_ui_role_updated_handler(newRole);

    EARBUDS_TRACE(0,
        "%s newRole=%d",
        __func__,
        newRole);

    /*
     * On TWS link loss, both ears change their UI role to UNKNOWN. The
     * previous ACL-state callback can run only on the ear that initiated
     * the disconnect (R2 in the latest test), which has no phone link.
     *
     * This callback is also received by the remaining phone/BLE owner (L2),
     * so it is the reliable place to invalidate the Peer battery in App.
     */
    if ((newRole == TWS_UI_UNKNOWN) &&
        (last_tws_ui_role != TWS_UI_UNKNOWN) &&
        app_bt_ibrt_has_mobile_link_connected())
    {
        EARBUDS_TRACE(0,
            "[BAT31] TWS peer lost, role %d -> UNKNOWN, push peer=FF",
            last_tws_ui_role);

        sparrow_push_battery_level_notify(true);
    }

    last_tws_ui_role = newRole;

    extern int bt_sco_chain_set_master_role(bool is_master);
    extern void bt_media_set_current_media(uint16_t stream_type);
    extern void bt_media_set_media_type(uint16_t stream_type, uint8_t device_id);
    extern int app_audio_sendrequest(uint8_t status, uint8_t op, uint32_t param);

    bt_sco_chain_set_master_role(newRole == TWS_UI_MASTER);

#ifdef BT_HFP_SUPPORT
    if (newRole == TWS_UI_MASTER)
    {
        uint8_t curr_sco = app_bt_audio_get_curr_playing_sco();
        uint8_t device_id = curr_sco;

        EARBUDS_TRACE(1,
            "[ROLE_SWITCH][HFP] curr_sco=%d",
            curr_sco);

        if (device_id == BT_DEVICE_INVALID_ID)
        {
            device_id = app_bt_audio_get_hfp_device_for_user_action();

            EARBUDS_TRACE(1,
                "[ROLE_SWITCH][HFP] hfp_user_action_dev=%d",
                device_id);
        }

        if (device_id != BT_DEVICE_INVALID_ID)
        {
            BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

            EARBUDS_TRACE(1,
                "[ROLE_SWITCH][HFP] curr_device=%p",
                curr_device);

            if (curr_device)
            {
                if (!curr_device->acl_is_connected)
                {
                    EARBUDS_TRACE(1,
                        "[ROLE_SWITCH][HFP] skip, mobile acl not connected device=%d",
                        device_id);
                    return;
                }

                if (!curr_device->hf_channel)
                {
                    EARBUDS_TRACE(1,
                        "[ROLE_SWITCH][HFP] skip, hf_channel null device=%d",
                        device_id);
                    return;
                }

                EARBUDS_TRACE(0,
                    "[ROLE_SWITCH][HFP] call hfp ibrt role switch handle");

                btif_hfp_ibrt_role_switch_handle(&curr_device->remote);

                EARBUDS_TRACE(0,
                    "[ROLE_SWITCH][HFP] hfp role switch handle done");

                if (curr_sco != BT_DEVICE_INVALID_ID)
                {
                    EARBUDS_TRACE(1,
                        "[ROLE_SWITCH][HFP] sco active, restart hfp pcm device=%d",
                        device_id);

                    ntt_hfp_pcm_force_restart_after_role_switch(device_id);
                }
                else
                {
                    EARBUDS_TRACE(1,
                        "[ROLE_SWITCH][HFP] no sco, create hfp audio link device=%d",
                        device_id);

                    app_ibrt_if_hf_create_audio_link(device_id);
                }
            }
        }
        else
        {
            EARBUDS_TRACE(0,
                "[ROLE_SWITCH][HFP] no hfp device");
        }
    }
#endif
}

bool app_ibrt_customif_disallow_pagescan()
{
    return false;
}

bool app_ibrt_customif_disallow_reconnect_mobile()
{
#ifdef AUDIO_LINEIN
    if (bt_media_cur_is_linein_stream())
    {
        EARBUDS_TRACE(0,"aux mode, disallow reconnect mobile");
        return true;
    }
#endif

    return false;
}

static bool ntt_case_close_both_in_case(void)
{
    return (ntt_case_state_get_local() == NTT_CASE_STATE_IN_CASE) &&
           (ntt_case_state_get_peer() == NTT_CASE_STATE_IN_CASE);
}

extern "C" bool ntt_case_close_role_switch_can_shutdown(void)
{
    if (ntt_case_close_both_in_case())
    {
        EARBUDS_TRACE(0,"[POWER_OFF][FAST] both in case -> allow shutdown");

        return true;
    }

    if (!bts_tws_if_is_tws_link_connected())
    {
        return true;
    }

    return (app_ibrt_if_get_ui_role() != TWS_UI_MASTER);
}

extern "C" bool ntt_case_close_try_role_switch_before_shutdown(void)
{
    /*
     * Test24-A: Only hand Master to the earbud that is confirmed
     * OUT_CASE. BOTH IN_CASE (or UNKNOWN peer) must not switch.
     */
    NTT_CASE_STATE_E local_state = ntt_case_state_get_local();
    NTT_CASE_STATE_E peer_state = ntt_case_state_get_peer();
    TWS_UI_ROLE_E role = app_ibrt_if_get_ui_role();
    bool tws_connected = bts_tws_if_is_tws_link_connected();

    EARBUDS_TRACE(4,
        "[NTT_INBOX_ROLE][TEST24A] local=%d peer=%d role=%d tws=%d",
        local_state, peer_state, role, tws_connected);

    if (local_state != NTT_CASE_STATE_IN_CASE ||
        peer_state != NTT_CASE_STATE_OUT_CASE)
    {
        EARBUDS_TRACE(2,
            "[NTT_INBOX_ROLE][TEST24A] skip switch: local=%d peer=%d",
            local_state, peer_state);
        return false;
    }

    if (tws_connected && role == TWS_UI_MASTER)
    {
        if (g_ntt_inbox_role_pending)
        {
            EARBUDS_TRACE(0,"[NTT_INBOX_ROLE][TEST24C] request already pending");
            return true;
        }
        /* A previous shutdown flag must never block a new IN_CASE cycle. */
        EARBUDS_TRACE(0,"[NTT_INBOX_ROLE][TEST24C] MASTER IN PEER OUT -> request SLAVE");
        bool requested = app_ui_user_role_switch(false);
        if (requested)
        {
            g_ntt_inbox_role_pending = true;
            g_ntt_case_close_wait_poweroff = true;
        }
        else
        {
            g_ntt_case_close_wait_poweroff = false;
            EARBUDS_TRACE(0,"[NTT_INBOX_ROLE][TEST24C] request rejected; schedule retry");
            ntt_inbox_role_schedule_retry();
        }
        return requested;
    }

    return false;
}

extern "C" void ntt_case_close_role_switch_reset(void)
{
    g_ntt_case_close_wait_poweroff = false;
    ntt_inbox_role_stop();
}


#define NTT_FIRST_OUT_ROLE_CHECK_MS          100
#define NTT_FIRST_OUT_ROLE_CHECK_MAX_COUNT   30

/*
 * true：
 * 本機是先離盒者，允許成為 Master 並回連手機。
 */
static bool g_ntt_first_out_owner = false;

/*
 * 避免重複要求 role switch。
 */
static bool g_ntt_first_out_role_switch_requested = false;

/*
 * 避免重複執行 opening reconnect。
 */
static bool g_ntt_first_out_reconnect_started = false;
/* Set only when an actual mobile reconnect is initiated. */
static bool g_ntt_first_out_reconnect_inflight = false;

/*
 * Test23-G diagnostic only: observe the result of an opening reconnect
 * without starting another page or changing the reconnect policy.
 */
#define NTT_FIRST_OUT_RECONNECT_DIAG_MS 12000
static void ntt_first_out_reconnect_diag_handler(void const *param);
osTimerDef(NTT_FIRST_OUT_RECONNECT_DIAG_TIMER, ntt_first_out_reconnect_diag_handler);
static osTimerId g_ntt_first_out_reconnect_diag_timer = NULL;
static uint32_t g_ntt_first_out_reconnect_diag_seq = 0;

static void ntt_first_out_reconnect_diag_handler(void const *param)
{
    (void)param;
    EARBUDS_TRACE(9,
        "[NTT_FIRST_OUT][TEST23G] PAGE_CHECK seq=%u local=%d peer=%d role=%d tws=%d mobile=%d snoop=%d owner=%d started=%d inflight=%d",
        g_ntt_first_out_reconnect_diag_seq,
        ntt_case_state_get_local(),
        ntt_case_state_get_peer(),
        app_ibrt_if_get_ui_role(),
        bts_tws_if_is_tws_link_connected(),
        app_bt_ibrt_has_mobile_link_connected(),
        app_bt_ibrt_has_snoop_link_connected(),
        g_ntt_first_out_owner,
        g_ntt_first_out_reconnect_started,
        g_ntt_first_out_reconnect_inflight);
}


/*
 * true:
 * 本機在本輪 Case-Out 流程中已明確被判定為先離盒者。
 *
 * 這個 flag 不依賴目前 Master / Slave role，
 * 必須跨過 TWS role switch 保留。
 */
static bool g_ntt_local_was_first_out = false;

static uint8_t g_ntt_first_out_role_check_count = 0;

static void ntt_first_out_role_check_handler(void const *param);

osTimerDef(NTT_FIRST_OUT_ROLE_CHECK_TIMER,ntt_first_out_role_check_handler);

static osTimerId g_ntt_first_out_role_check_timer = NULL;

/*
 * true:
 * 本輪雙耳都在盒內時，已送過 Pause。
 */
static bool g_ntt_both_in_pause_sent = false;

/*
 * 是否已經是 Master。
 *
 * 根據你目前的 log：
 * role=0 是 Master
 * role=1 是 Slave
 *
 * 建議仍使用 SDK enum，不要直接判斷 0。
 */
static bool ntt_first_out_is_master(void)
{
    return
        app_ibrt_if_get_ui_role() ==
        TWS_UI_MASTER;
}


/*
 * 停止角色確認 timer。
 */
static void ntt_first_out_role_check_stop(void)
{
    if (g_ntt_first_out_role_check_timer != NULL)
    {
        osTimerStop(g_ntt_first_out_role_check_timer);
    }

    g_ntt_first_out_role_check_count = 0;
}


/*
 * 啟動／重新啟動角色確認 timer。
 */
static void ntt_first_out_role_check_start(void)
{
    if (g_ntt_first_out_role_check_timer == NULL)
    {
        g_ntt_first_out_role_check_timer = osTimerCreate(osTimer(NTT_FIRST_OUT_ROLE_CHECK_TIMER),osTimerOnce,NULL);
    }

    if (g_ntt_first_out_role_check_timer == NULL)
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT] create role timer failed");
        return;
    }

    osTimerStop(g_ntt_first_out_role_check_timer);
    osTimerStart(g_ntt_first_out_role_check_timer,NTT_FIRST_OUT_ROLE_CHECK_MS);
}


/*
 * 只有 first-out owner 且已經是 Master，
 * 才允許發起手機回連。
 */
static void ntt_first_out_start_mobile_reconnect(void)
{
    /*
     * Case 1:
     * No mobile pairing record exists.
     *
     * Product requirement:
     * stay in pairing mode and do NOT start
     * automatic mobile reconnect.
     */
    if (ntt_first_no_mobile_pair_mode)
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT] skip reconnect: no mobile record");
        return;
    }

    /*
     * Case 2:
     * Mobile record exists, but the user explicitly
     * requested manual pairing.
     *
     * Automatic reconnect must stay blocked.
     */
    if (ntt_user_manual_pairing_request || pairing_exited_on_out)
    {
        EARBUDS_TRACE(2,"[NTT_FIRST_OUT] skip reconnect: manual pairing active request=%d exit_block=%d",
            ntt_user_manual_pairing_request,
            pairing_exited_on_out);

        return;
    }

    /*
     * From here:
     *
     * - mobile record exists
     * - not in explicit manual pairing
     *
     * Normal First-Out reconnect is allowed.
     */

    if (!g_ntt_first_out_owner)
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT] reconnect denied: not owner");
        return;
    }

    if (g_ntt_first_out_reconnect_started)
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT] reconnect already started");
        return;
    }

    if (!ntt_case_state_is_local_out())
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT] reconnect denied: local not OUT_CASE");
        return;
    }

    /*
     * Test6: A genuine local OUT_CASE event may reconnect even when
     * the peer remains IN_CASE. Test5 still prevents the peer IN_CASE
     * callback itself from starting a reconnect.
     */
    if (ntt_case_state_get_peer() == NTT_CASE_STATE_IN_CASE &&
        !g_ntt_local_was_first_out)
    {
        EARBUDS_TRACE(0,"[NTT_INBOX] BLOCK reconnect: peer IN_CASE without local put-out owner");
        return;
    }

    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT] reconnect denied: TWS disconnected");
        return;
    }

    if (!ntt_first_out_is_master())
    {
        EARBUDS_TRACE(1,"[NTT_FIRST_OUT] reconnect wait: role=%d",app_ibrt_if_get_ui_role());
        return;
    }

    /*
     * Test R8: a local IBRT snoop handle means the phone ACL is already
     * represented by the peer. Do not page the same phone again.
     * Keep this separate from the direct mobile ACL check below.
     */
    if (app_bt_ibrt_has_snoop_link_connected())
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT][R8] skip mobile reconnect: snoop already connected");
        g_ntt_first_out_reconnect_started = true;
        return;
    }

    if (app_bt_ibrt_has_mobile_link_connected())
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT] mobile already connected");
        g_ntt_first_out_reconnect_started = true;
        return;
    }

    g_ntt_first_out_reconnect_started = true;
    g_ntt_first_out_reconnect_inflight = true;

    EARBUDS_TRACE(3,"[NTT_FIRST_OUT] MASTER reconnect mobile local=%d peer=%d",
        ntt_case_state_get_local(),
        ntt_case_state_get_peer());

    ++g_ntt_first_out_reconnect_diag_seq;
    EARBUDS_TRACE(9,
    "[NTT_FIRST_OUT][TEST23G] PAGE_START seq=%u local=%d peer=%d role=%d tws=%d mobile=%d snoop=%d owner=%d started=%d",
    g_ntt_first_out_reconnect_diag_seq,
    ntt_case_state_get_local(),
    ntt_case_state_get_peer(),
    app_ibrt_if_get_ui_role(),
    bts_tws_if_is_tws_link_connected(),
    app_bt_ibrt_has_mobile_link_connected(),
    app_bt_ibrt_has_snoop_link_connected(),
    g_ntt_first_out_owner,
    g_ntt_first_out_reconnect_started);

    if (g_ntt_first_out_reconnect_diag_timer == NULL)
    {
    g_ntt_first_out_reconnect_diag_timer =
        osTimerCreate(osTimer(NTT_FIRST_OUT_RECONNECT_DIAG_TIMER), osTimerOnce, NULL);
    }
    if (g_ntt_first_out_reconnect_diag_timer != NULL)
    {
    osTimerStop(g_ntt_first_out_reconnect_diag_timer);
    osTimerStart(g_ntt_first_out_reconnect_diag_timer, NTT_FIRST_OUT_RECONNECT_DIAG_MS);
    }
    else
    {
    EARBUDS_TRACE(0, "[NTT_FIRST_OUT][TEST23G] PAGE_CHECK timer create failed");
    }

    app_bt_profile_connect_manager_opening_reconnect();
}


/*
 * Recovery:
 *
 * 發生下列狀態時，由目前 Master 接手：
 *
 * 1. 本機已 OUT_CASE
 * 2. 手機尚未連線
 * 3. TWS Link 已建立
 * 4. 本機目前為 Master
 */
static void ntt_first_out_master_recovery(const char *reason)
{
    /*
     * No mobile record:
     * pairing mode has priority.
     */
    if (ntt_first_no_mobile_pair_mode)
    {
        EARBUDS_TRACE(0,"[NTT_FIRST_OUT][RECOVERY] skip: no mobile record");
        return;
    }

    /*
     * Explicit manual pairing:
     * do not start automatic mobile reconnect.
     */
    if (ntt_user_manual_pairing_request || pairing_exited_on_out)
    {
        EARBUDS_TRACE(2,"[NTT_FIRST_OUT][RECOVERY] skip: manual pairing request=%d exit_block=%d",
            ntt_user_manual_pairing_request,
            pairing_exited_on_out);

        return;
    }

    NTT_CASE_STATE_E local_state =
        ntt_case_state_get_local();

    NTT_CASE_STATE_E peer_state =
        ntt_case_state_get_peer();

    bool tws_connected =
        bts_tws_if_is_tws_link_connected();

    bool mobile_connected =
        app_bt_ibrt_has_mobile_link_connected();

    TWS_UI_ROLE_E ui_role =
        app_ibrt_if_get_ui_role();

    EARBUDS_TRACE(
        8,
        "[NTT_FIRST_OUT][RECOVERY] reason=%s "
        "local=%d peer=%d role=%d "
        "tws=%d mobile=%d owner=%d started=%d",
        reason ? reason : "NULL",
        local_state,
        peer_state,
        ui_role,
        tws_connected,
        mobile_connected,
        g_ntt_first_out_owner,
        g_ntt_first_out_reconnect_started);

    /*
     * 已有手機連線，不需要 Recovery。
     */
    if (mobile_connected)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT][RECOVERY] "
            "mobile already connected");

        g_ntt_first_out_reconnect_started = true;
        return;
    }

    /*
     * 本機必須已離盒。
     */
    if (local_state != NTT_CASE_STATE_OUT_CASE)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT][RECOVERY] "
            "local not OUT");

        return;
    }

    /*
     * 必須已有 TWS Link。
     */
    if (!tws_connected)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT][RECOVERY] "
            "TWS disconnected");

        return;
    }

    /*
     * Recovery 只能由目前 Master 執行。
     */
    if (!ntt_first_out_is_master())
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT][RECOVERY] "
            "local is SLAVE");

        return;
    }

    /*
     * ===== 重點修改 =====
     *
     * 不相信上一輪留下來的 owner /
     * reconnect_started。
     *
     * 手機目前沒有連線，
     * 表示允許重新開始 reconnect。
     */
    g_ntt_first_out_owner = true;
    g_ntt_first_out_role_switch_requested = false;
    g_ntt_first_out_reconnect_started = false;
    g_ntt_first_out_reconnect_inflight = false;
    g_ntt_first_out_role_check_count = 0;

    ntt_first_out_role_check_stop();

    EARBUDS_TRACE(
        0,
        "[NTT_FIRST_OUT][RECOVERY] "
        "MASTER force reconnect");

    /*
     * 真正重新發起 opening reconnect。
     */
    ntt_first_out_start_mobile_reconnect();
}


/*
 * Slave 呼叫 role switch 後，
 * 由 timer 等待角色真正變成 Master。
 */
static void ntt_first_out_role_check_handler(
    void const *param)
{
    (void)param;

    EARBUDS_TRACE(
        5,
        "[NTT_FIRST_OUT] role check owner=%d role=%d "
        "local=%d peer=%d cnt=%u",
        g_ntt_first_out_owner,
        app_ibrt_if_get_ui_role(),
        ntt_case_state_get_local(),
        ntt_case_state_get_peer(),
        g_ntt_first_out_role_check_count);

    /*
     * 本機已經不是 first-out owner，停止流程。
     */
    if (!g_ntt_first_out_owner)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] role check stop: owner cleared");

        ntt_first_out_role_check_stop();
        return;
    }

    /*
     * 本機重新入盒時，停止角色切換與回連流程。
     */
    if (!ntt_case_state_is_local_out())
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] role check stop: local IN_CASE");

        ntt_first_out_role_check_stop();
        return;
    }

    /*
     * 手機已經連上。
     */
    if (app_bt_ibrt_has_mobile_link_connected())
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] role check stop: "
            "mobile connected");

        g_ntt_first_out_reconnect_started = true;
        g_ntt_first_out_role_switch_requested = false;

        ntt_first_out_role_check_stop();
        return;
    }

    /*
     * 角色切換已完成。
     */
    if (ntt_first_out_is_master())
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] role switch completed -> MASTER");

        g_ntt_first_out_role_switch_requested = false;

        ntt_first_out_role_check_stop();

        ntt_first_out_start_mobile_reconnect();
        return;
    }

    g_ntt_first_out_role_check_count++;

    if (g_ntt_first_out_role_check_count >=
        NTT_FIRST_OUT_ROLE_CHECK_MAX_COUNT)
    {
        EARBUDS_TRACE(
            2,
            "[NTT_FIRST_OUT] role switch timeout role=%d cnt=%u",
            app_ibrt_if_get_ui_role(),
            g_ntt_first_out_role_check_count);

        g_ntt_first_out_role_switch_requested = false;

        /*
         * 角色沒有切換成功，不能讓 Slave 回連手機。
         */
        ntt_first_out_role_check_stop();
        return;
    }
    EARBUDS_TRACE(0,"[NTT_FIRST_OUT] ntt_first_out_role_check_start");
    ntt_first_out_role_check_start();
}


/*
 * 先離盒者執行：
 *
 * 1. 設定 owner。
 * 2. 已是 Master：直接回連。
 * 3. 是 Slave：要求切成 Master。
 * 4. Timer 等待切換完成後回連。
 */
void ntt_first_out_take_master_and_reconnect(void)
{
    /*
     * 呼叫到這裡代表本機已被確認為 First-Out。
     *
     * 此身份必須跨過：
     * 1. Peer 後續也 OUT
     * 2. TWS Role Switch
     * 3. callback 順序變化
     */
    g_ntt_local_was_first_out = true;

    /*
     * 第一次進入時建立 owner。
     */
    if (!g_ntt_first_out_owner)
    {
        g_ntt_first_out_owner = true;
        g_ntt_first_out_reconnect_started = false;
        g_ntt_first_out_role_check_count = 0;

        EARBUDS_TRACE(
            5,
            "[NTT_FIRST_OUT] claim owner role=%d local=%d "
            "peer=%d tws=%d mobile=%d",
            app_ibrt_if_get_ui_role(),
            ntt_case_state_get_local(),
            ntt_case_state_get_peer(),
            bts_tws_if_is_tws_link_connected(),
            app_bt_ibrt_has_mobile_link_connected());
    }
    else
    {
        EARBUDS_TRACE(
            3,
            "[NTT_FIRST_OUT] owner already set "
            "role=%d switch=%d started=%d",
            app_ibrt_if_get_ui_role(),
            g_ntt_first_out_role_switch_requested,
            g_ntt_first_out_reconnect_started);
    }

    /*
     * 已是 Master：
     * 直接回連手機。
     */
    if (ntt_first_out_is_master())
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] already MASTER -> reconnect");

        g_ntt_first_out_role_switch_requested = false;

        ntt_first_out_role_check_stop();

        ntt_first_out_start_mobile_reconnect();
        return;
    }

    /*
     * 目前仍是 Slave：
     * First-Out Slave 必須要求切成 Master。
     */
    if (!g_ntt_first_out_role_switch_requested)
    {
        g_ntt_first_out_role_switch_requested = true;

        EARBUDS_TRACE(
            1,
            "[NTT_FIRST_OUT] request role switch role=%d",
            app_ibrt_if_get_ui_role());

        app_ui_user_role_switch(true);
    }
    else
    {
        EARBUDS_TRACE(
            1,
            "[NTT_FIRST_OUT] role switch already requested "
            "role=%d",
            app_ibrt_if_get_ui_role());
    }

    /*
     * 持續確認 Role Switch 是否完成。
     */
    EARBUDS_TRACE(
        0,
        "[NTT_FIRST_OUT] role check start");

    ntt_first_out_role_check_start();
}


/*
 * 後離盒者執行：
 *
 * 不搶 owner、不切 Master、不回連手機。
 */
static void ntt_later_out_keep_slave(void)
{
    /*
     * 本機已明確是 Later-Out。
     *
     * 不搶 owner、不切 Master、不回連手機。
     */
    g_ntt_first_out_owner = false;
    g_ntt_first_out_role_switch_requested = false;
    g_ntt_first_out_reconnect_started = false;
    g_ntt_first_out_reconnect_inflight = false;
    g_ntt_local_was_first_out = false;
    g_ntt_first_out_role_check_count = 0;

    ntt_first_out_role_check_stop();

    EARBUDS_TRACE(
        4,
        "[NTT_FIRST_OUT] later-out keep follower "
        "role=%d local=%d peer=%d",
        app_ibrt_if_get_ui_role(),
        ntt_case_state_get_local(),
        ntt_case_state_get_peer());

    /*
     * Later-Out 不執行：
     *
     * app_ui_user_role_switch(true);
     * app_bt_profile_connect_manager_opening_reconnect();
     */
}

/*
 * 本機重新入盒時清除本輪 first-out 狀態。
 */
static void ntt_first_out_reset_local(void)
{
    EARBUDS_TRACE(
        5,
        "[NTT_FIRST_OUT] reset owner=%d switch=%d "
        "reconnect=%d was_first=%d",
        g_ntt_first_out_owner,
        g_ntt_first_out_role_switch_requested,
        g_ntt_first_out_reconnect_started,
        g_ntt_local_was_first_out);

    g_ntt_first_out_owner = false;
    g_ntt_first_out_role_switch_requested = false;
    g_ntt_first_out_reconnect_started = false;
    g_ntt_local_was_first_out = false;
    g_ntt_first_out_role_check_count = 0;

    ntt_first_out_role_check_stop();
}

/*
 * Slave 離盒時，主動將本機電量推送給 Master。
 */
static void ntt_case_out_slave_push_battery(void)
{
    bool tws_connected;
    uint8_t local_battery;
    TWS_UI_ROLE_E ui_role;

    tws_connected =
        bts_tws_if_is_tws_link_connected();

    ui_role =
        app_ibrt_if_get_ui_role();

    EARBUDS_TRACE(
        2,
        "[BAT][CASE_OUT_PUSH] tws=%d role=%d",
        tws_connected,
        ui_role);

    if (!tws_connected)
    {
        EARBUDS_TRACE(
            0,
            "[BAT][CASE_OUT_PUSH] skip, tws=0");
        return;
    }

    /*
     * 只允許 Slave 主動推送電量給 Master。
     *
     * 如果目前 SDK 的 Slave enum 名稱不是 TWS_UI_SLAVE，
     * 請替換成專案實際使用的 Slave role 定義。
     */
    if (ui_role != TWS_UI_SLAVE)
    {
        EARBUDS_TRACE(
            1,
            "[BAT][CASE_OUT_PUSH] skip, not slave role=%d",
            ui_role);
        return;
    }

    local_battery =
        app_battery_current_level();

    if (local_battery > 100)
    {
        EARBUDS_TRACE(
            1,
            "[BAT][CASE_OUT_PUSH] invalid battery=%u",
            local_battery);

        return;
    }

    EARBUDS_TRACE(
        1,
        "[BAT][CASE_OUT_PUSH][SLAVE->MASTER] battery=%u",
        local_battery);

    app_ibrt_customif_cmd_sync_battery_level(
        local_battery);
}

/*
 * 音樂暫停模式：
 *
 * 1: 任一耳放入充電盒，立即暫停音樂。
 *
 * 0: 雙耳都放入充電盒後，才暫停音樂。
 */
#define NTT_PAUSE_ON_ANY_EAR_IN_CASE 0
/* Test24-D: confirm both case states after 200ms. */
#define NTT_BOTH_IN_PAUSE_CONFIRM_MS 200
static bool g_ntt_both_in_pause_confirm_pending = false;
static void ntt_both_in_pause_confirm_cb(void const *param);
osTimerDef(NTT_BOTH_IN_PAUSE_CONFIRM_TIMER, ntt_both_in_pause_confirm_cb);
static osTimerId g_ntt_both_in_pause_confirm_timer = NULL;
static void ntt_both_in_pause_confirm_cancel(void)
{
    if (g_ntt_both_in_pause_confirm_timer != NULL)
        osTimerStop(g_ntt_both_in_pause_confirm_timer);
    g_ntt_both_in_pause_confirm_pending = false;
}
static void ntt_both_in_pause_confirm_cb(void const *param)
{
    (void)param;
    if (!g_ntt_both_in_pause_confirm_pending)
        return;
    g_ntt_both_in_pause_confirm_pending = false;
    NTT_CASE_STATE_E local = ntt_case_state_get_local();
    NTT_CASE_STATE_E peer = ntt_case_state_get_peer();
    bool mobile = app_bt_ibrt_has_mobile_link_connected();
    EARBUDS_TRACE(4, "[NTT_CASE_PAUSE][TEST24D] confirm local=%d peer=%d mobile=%d sent=%d",
                 local, peer, mobile, g_ntt_both_in_pause_sent);
    if (local == NTT_CASE_STATE_IN_CASE &&
        peer == NTT_CASE_STATE_IN_CASE && mobile && !g_ntt_both_in_pause_sent)
    {
        g_ntt_both_in_pause_sent = true;
        EARBUDS_TRACE(0, "[NTT_CASE_PAUSE][TEST24D] confirmed both IN -> pause");
        app_key_handle_pause_music_on_pogo_in();
    }
}


/*
 * Case State 改變時檢查是否需要暫停音樂。
 *
 * 為避免 Master 與 Slave 同時發出 AVRCP Pause，
 * 只允許目前持有手機連線的一耳執行。
 */
static void ntt_case_check_pause_music_when_both_in(void)
{
    NTT_CASE_STATE_E local_state =
        ntt_case_state_get_local();

    NTT_CASE_STATE_E peer_state =
        ntt_case_state_get_peer();

    bool mobile_connected =
        app_bt_ibrt_has_mobile_link_connected();

#if NTT_PAUSE_ON_ANY_EAR_IN_CASE

    bool pause_condition =
        local_state == NTT_CASE_STATE_IN_CASE ||
        peer_state == NTT_CASE_STATE_IN_CASE;

#else

    bool pause_condition =
        local_state == NTT_CASE_STATE_IN_CASE &&
        peer_state == NTT_CASE_STATE_IN_CASE;

#endif

    EARBUDS_TRACE(
        5,
        "[NTT_CASE_PAUSE] mode=%d local=%d peer=%d "
        "mobile=%d sent=%d",
        NTT_PAUSE_ON_ANY_EAR_IN_CASE,
        local_state,
        peer_state,
        mobile_connected,
        g_ntt_both_in_pause_sent);

    /*
     * 尚未符合 Pause 條件：
     *
     * 代表目前雙耳都在盒外，重置旗標。
     * 下一次任一耳重新入盒時，可以再次送出 Pause。
     */
    if (!pause_condition)
    {
        ntt_both_in_pause_confirm_cancel();
        if (g_ntt_both_in_pause_sent)
        {
            EARBUDS_TRACE(
                0,
                "[NTT_CASE_PAUSE] reset, "
                "pause condition cleared");
        }

        g_ntt_both_in_pause_sent = false;
        return;
    }

    /*
     * 本輪已送過 Pause，不重複送出。
     */
    if (g_ntt_both_in_pause_sent)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_CASE_PAUSE] already sent");

        return;
    }

    /*
     * 只允許持有手機 Link 的耳機送 AVRCP Pause。
     *
     * 通常由目前 Master 執行。
     */
    if (!mobile_connected)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_CASE_PAUSE] pause condition met, "
            "but no local mobile link");

        return;
    }

    /* Test24-D: do not pause until the delayed recheck. */
#if !NTT_PAUSE_ON_ANY_EAR_IN_CASE
    if (!g_ntt_both_in_pause_confirm_pending)
    {
        if (g_ntt_both_in_pause_confirm_timer == NULL)
            g_ntt_both_in_pause_confirm_timer =
                osTimerCreate(osTimer(NTT_BOTH_IN_PAUSE_CONFIRM_TIMER), osTimerOnce, NULL);
        if (g_ntt_both_in_pause_confirm_timer != NULL)
        {
            g_ntt_both_in_pause_confirm_pending = true;
            osTimerStart(g_ntt_both_in_pause_confirm_timer, NTT_BOTH_IN_PAUSE_CONFIRM_MS);
            EARBUDS_TRACE(0, "[NTT_CASE_PAUSE][TEST24D] both IN -> confirm in 200ms");
        }
        else
            EARBUDS_TRACE(0, "[NTT_CASE_PAUSE][TEST24D] timer unavailable; no pause");
    }
    return;
#endif

    g_ntt_both_in_pause_sent = true;

#if NTT_PAUSE_ON_ANY_EAR_IN_CASE

    EARBUDS_TRACE(
        0,
        "[NTT_CASE_PAUSE] any ear IN "
        "-> pause music");

#else

    EARBUDS_TRACE(
        0,
        "[NTT_CASE_PAUSE] both ears IN "
        "-> pause music");

#endif

    app_key_handle_pause_music_on_pogo_in();
}


/*
 * 本機 Case State 改變 callback。
 */
extern "C" void ntt_tws_auth_diag_link_check(void);
extern "C" void ntt_case_state_local_changed_callback(NTT_CASE_STATE_E state)
{
    ntt_tws_auth_diag_link_check();
    NTT_CASE_STATE_E peer_state =
        ntt_case_state_get_peer();

    bool tws_connected =
        bts_tws_if_is_tws_link_connected();

    bool mobile_connected =
        app_bt_ibrt_has_mobile_link_connected();

    TWS_UI_ROLE_E ui_role =
        app_ibrt_if_get_ui_role();

    EARBUDS_TRACE(
        7,
        "[NTT_CASE_CB][LOCAL] state=%d peer=%d "
        "role=%d tws=%d mobile=%d owner=%d was_first=%d",
        state,
        peer_state,
        ui_role,
        tws_connected,
        mobile_connected,
        g_ntt_first_out_owner,
        g_ntt_local_was_first_out);

    /*
     * 本機入盒。
     */
    if (state == NTT_CASE_STATE_IN_CASE)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_CASE_CB][LOCAL] IN_CASE");

        pairing_exited_on_out = false;
        ntt_pairing_case_try_auto_start();

        ntt_case_check_pause_music_when_both_in();

        /* Test24-C: clear stale accepted/retry state on a new IN_CASE cycle. */
        ntt_inbox_role_stop();
        g_ntt_case_close_wait_poweroff = false;
        /* Test24-B: start role handover at the actual IN_CASE event. */
        ntt_case_close_try_role_switch_before_shutdown();
        ntt_first_out_reset_local();
        return;
    }

    /*
     * 非有效 OUT_CASE 狀態。
     */
    if (state != NTT_CASE_STATE_OUT_CASE)
    {
        EARBUDS_TRACE(
            1,
            "[NTT_CASE_CB][LOCAL] invalid state=%d",
            state);

        ntt_case_check_pause_music_when_both_in();
        return;
    }

    ntt_inbox_role_stop();
    g_ntt_case_close_wait_poweroff = false;
    EARBUDS_TRACE(4,
        "[NTT_PAIR_CASE][FIX4] LOCAL OUT before stop ui=%d discover=%d manual=%d access=%d",
        app_ui_in_pairing_mode(), get_er_discover_connectable_status(),
        ntt_manual_pairing_mode, app_bt_get_curr_access_mode());
    ntt_pairing_case_stop();
    EARBUDS_TRACE(2,
        "[NTT_PAIR_CASE][FIX4] LOCAL OUT after stop access=%d ui=%d",
        app_bt_get_curr_access_mode(), app_ui_in_pairing_mode());
    EARBUDS_TRACE(
        0,
        "[NTT_CASE_CB][LOCAL] OUT_CASE");

    EARBUDS_TRACE(
        3,
        "[NTT_CASE_CB][LOCAL] OUT_CASE "
        "ui_pair=%d discover=%d enable_pair=%d",
        app_ui_in_pairing_mode(),
        get_er_discover_connectable_status(),
        get_enable_pair_status());

    /*
    * Exit SDK pairing mode immediately when the earbud
    * changes to OUT_CASE.
    */
    if (app_ui_in_pairing_mode() || get_er_discover_connectable_status())
    {
        if (!ntt_dut_speech_tx_1mic_ns_bypass_get())
        {
            /*
            * Snapshot BEFORE app_ui_exit_pairing_mode().
            *
            * Pairing exit callback may clear
            * ntt_user_manual_pairing_request.
            */
            bool was_user_manual_pairing = ntt_user_manual_pairing_request;
            EARBUDS_TRACE(3,"[NTT_PAIR] OUT_CASE -> exit pairing first_no_mobile=%d manual_gate=%d user_manual=%d",
                ntt_first_no_mobile_pair_mode,
                ntt_manual_pairing_mode,
                was_user_manual_pairing);

            /*
            * OUT_CASE is NOT mobile pairing success.
            *
            * false means this is a forced / normal exit.
            */
            app_ui_exit_pairing_mode(false);

            /*
            * Only explicit manual pairing blocks reconnect.
            *
            * Automatic first-no-mobile pairing must NOT
            * incorrectly block First-Out reconnect.
            */
            pairing_exited_on_out = was_user_manual_pairing;
            EARBUDS_TRACE(1,"[NTT_PAIR] OUT_CASE pairing exit block_reconnect=%d",pairing_exited_on_out);
        }
        else
        {
            EARBUDS_TRACE(0,"[NTT_PAIR] OUT_CASE -> DTM keep pairing mode");
        }
    }

    /*
     * 本機離盒，重置雙耳入盒 Pause 旗標。
     */
    ntt_case_check_pause_music_when_both_in();

    /*
     * Slave 離盒時推送本機電量。
     */
    if (tws_connected)
    {
        ntt_case_out_slave_push_battery();
    }
    else
    {
        EARBUDS_TRACE(
            0,
            "[BAT][CASE_OUT_PUSH] wait, tws=0");
    }

    /*
     * 已有手機連線，不需要回連。
     */
    if (mobile_connected)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] local OUT, "
            "mobile already connected");

        g_ntt_first_out_reconnect_started = true;
        g_ntt_first_out_reconnect_inflight = false;
        return;
    }

    /*
     * First-Out 流程目前以 TWS Link 存在為前提。
     */
    if (!tws_connected)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] local OUT, "
            "wait TWS connection");

        return;
    }

    /*
     * Local OUT + Peer IN：
     * 本機明確是 First-Out。
     */
    if (peer_state == NTT_CASE_STATE_IN_CASE)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] local first OUT, peer still IN");

        g_ntt_local_was_first_out = true;

        ntt_first_out_take_master_and_reconnect();
        return;
    }

    /*
     * Local OUT + Peer UNKNOWN。
     */
    if (peer_state == NTT_CASE_STATE_UNKNOWN)
    {
        EARBUDS_TRACE(
            3,
            "[NTT_FIRST_OUT] peer UNKNOWN, "
            "role=%d was_first=%d",
            ui_role,
            g_ntt_local_was_first_out);

        /*
         * 如果之前已經明確確認本機 First-Out，
         * 即使 Peer 暫時 UNKNOWN，也必須繼續 owner flow。
         */
        if (g_ntt_local_was_first_out)
        {
            ntt_first_out_take_master_and_reconnect();
        }
        else if (ntt_first_out_is_master())
        {
            /*
             * 尚未能確認誰先出盒時，
             * 保留原本 Master recovery fallback。
             */
            ntt_first_out_master_recovery(
                "LOCAL_OUT_PEER_UNKNOWN_MASTER");
        }
        else
        {
            EARBUDS_TRACE(
                0,
                "[NTT_FIRST_OUT] peer UNKNOWN, "
                "SLAVE waits");
        }

        return;
    }

    /*
     * Test21-B: peer already OUT means this ear is later-out.
     * Do not claim First-Out ownership or request another role switch.
     * A second role switch during mobile reconnect may disrupt A2DP trigger.
     */
    if (peer_state == NTT_CASE_STATE_OUT_CASE &&
        !g_ntt_local_was_first_out)
    {
        EARBUDS_TRACE(3,
            "[NTT_FIRST_OUT][TEST21B] later-out peer OUT role=%d owner=%d started=%d",
            ui_role, g_ntt_first_out_owner, g_ntt_first_out_reconnect_started);
        /* Test23-B: later-out MASTER must recover when no owner exists. */
        if (ntt_first_out_is_master() &&
            !g_ntt_first_out_owner &&
            !g_ntt_first_out_reconnect_started &&
            !app_bt_ibrt_has_snoop_link_connected())
        {
            EARBUDS_TRACE(0, "[NTT_FIRST_OUT][TEST23B] LOCAL later-out MASTER recovery");
            ntt_first_out_master_recovery("TEST23B_LOCAL_LATER_OUT_MASTER");
        }
        else
        {
            ntt_later_out_keep_slave();
        }
        return;
    }

    /*
     * Local OUT + Peer OUT: continue an existing local
     * reconnect owner flow without duplicating the request.
     */
    if (peer_state == NTT_CASE_STATE_OUT_CASE)
    {
        if (g_ntt_local_was_first_out)
        {
            /*
             * 本機就是 First-Out。
             */
            if (ntt_first_out_is_master())
            {
                EARBUDS_TRACE(
                    3,
                    "[NTT_FIRST_OUT] BOTH OUT, "
                    "FIRST-OUT already MASTER -> reconnect "
                    "owner=%d started=%d",
                    g_ntt_first_out_owner,
                    g_ntt_first_out_reconnect_started);

                /*
                 * 確保 owner 存在。
                 * 不要清 reconnect_started。
                 */
                g_ntt_first_out_owner = true;
                g_ntt_first_out_role_switch_requested = false;

                ntt_first_out_role_check_stop();

                ntt_first_out_start_mobile_reconnect();
            }
            else
            {
                EARBUDS_TRACE(
                    3,
                    "[NTT_FIRST_OUT] BOTH OUT, "
                    "SLAVE was FIRST-OUT -> continue owner flow "
                    "owner=%d switch=%d started=%d",
                    g_ntt_first_out_owner,
                    g_ntt_first_out_role_switch_requested,
                    g_ntt_first_out_reconnect_started);

                ntt_first_out_take_master_and_reconnect();
            }
        }
        else
        {
            /*
             * 本機不是 First-Out。
             *
             * 即使目前剛好還是 Master，
             * 也不能因為角色身份去搶 reconnect owner。
             */
            EARBUDS_TRACE(
                2,
                "[NTT_FIRST_OUT] BOTH OUT, "
                "local is LATER-OUT -> no reconnect "
                "role=%d owner=%d",
                ui_role,
                g_ntt_first_out_owner);

            ntt_later_out_keep_slave();
        }

        return;
    }

    EARBUDS_TRACE(
        1,
        "[NTT_FIRST_OUT] unexpected peer state=%d",
        peer_state);
}


/*
 * Peer Case State 改變 callback。
 */
extern "C"
void ntt_case_state_peer_changed_callback(
    NTT_CASE_STATE_E state)
{
    ntt_tws_auth_diag_link_check();
    NTT_CASE_STATE_E local_state =
        ntt_case_state_get_local();

    bool tws_connected =
        bts_tws_if_is_tws_link_connected();

    bool mobile_connected =
        app_bt_ibrt_has_mobile_link_connected();

    TWS_UI_ROLE_E ui_role =
        app_ibrt_if_get_ui_role();

    bool both_out =
        local_state == NTT_CASE_STATE_OUT_CASE &&
        state == NTT_CASE_STATE_OUT_CASE;

    EARBUDS_TRACE(
        9,
        "[NTT_CASE_CB][PEER] peer=%d local=%d "
        "role=%d owner=%d was_first=%d both_out=%d "
        "tws=%d mobile=%d",
        state,
        local_state,
        ui_role,
        g_ntt_first_out_owner,
        g_ntt_local_was_first_out,
        both_out,
        tws_connected,
        mobile_connected);

    /*
     * Peer 狀態更新後，也要檢查雙耳入盒 Pause。
     */
    ntt_case_check_pause_music_when_both_in();
    ntt_pairing_case_try_auto_start();

    /* Test24-B: if peer state arrives after local IN, retry eligibility. */
    if (local_state == NTT_CASE_STATE_IN_CASE &&
        state == NTT_CASE_STATE_OUT_CASE)
    {
        ntt_case_close_try_role_switch_before_shutdown();
    }

    /*
     * Peer IN_CASE。
     */
    if (state == NTT_CASE_STATE_IN_CASE)
    {
        if (local_state == NTT_CASE_STATE_IN_CASE)
        {
            ntt_inbox_role_stop();
            g_ntt_case_close_wait_poweroff = false;
        }
        EARBUDS_TRACE(
            0,
            "[NTT_CASE_CB][PEER] peer IN_CASE");

        /*
         * Test5: Peer OUT->IN is an earbud put-in event, NOT
         * a local first-out event. Preserve the current mobile
         * state; never initiate reconnect from peer IN_CASE.
         * Existing mobile links are intentionally untouched.
         */
        /*
         * Test23-F: Peer IN_CASE is a new cycle boundary while local
         * stays OUT_CASE. The previous opening_reconnect may already
         * have connected and disconnected without another case callback;
         * in that case inflight remains stale (Test23-E odd/even failure).
         *
         * Invalidate the previous peer-out owner and reconnect flags
         * here. Peer IN never pages the phone. Test23-C's duplicate-page
         * guard remains in the same-cycle PEER OUT path.
         *
         * A very fast IN->OUT transition while a page is genuinely
         * pending still needs separate reconnect-completion tracking.
         */
        if (local_state == NTT_CASE_STATE_OUT_CASE)
        {
            EARBUDS_TRACE(5,
                "[NTT_FIRST_OUT][TEST23F] PEER IN new cycle reset mobile=%d owner=%d started=%d inflight=%d",
                mobile_connected,
                g_ntt_first_out_owner,
                g_ntt_first_out_reconnect_started,
                g_ntt_first_out_reconnect_inflight);
            g_ntt_first_out_owner = false;
            g_ntt_local_was_first_out = false;
            g_ntt_first_out_reconnect_started = false;
            g_ntt_first_out_reconnect_inflight = false;
            g_ntt_first_out_role_switch_requested = false;
            ntt_first_out_role_check_stop();

            if (!mobile_connected)
            {
                EARBUDS_TRACE(0,
                    "[NTT_INBOX] peer IN_CASE, mobile disconnected: skip first-out reconnect");
            }
        }

        return;
    }

    /*
     * 非 OUT_CASE 不處理。
     */
    if (state != NTT_CASE_STATE_OUT_CASE)
    {
        EARBUDS_TRACE(
            1,
            "[NTT_CASE_CB][PEER] invalid state=%d",
            state);

        return;
    }

    EARBUDS_TRACE(4,
        "[NTT_PAIR_CASE][FIX4] PEER OUT before stop ui=%d discover=%d manual=%d access=%d",
        app_ui_in_pairing_mode(), get_er_discover_connectable_status(),
        ntt_manual_pairing_mode, app_bt_get_curr_access_mode());
    ntt_pairing_case_stop();
    EARBUDS_TRACE(2,
        "[NTT_PAIR_CASE][FIX4] PEER OUT after stop access=%d ui=%d",
        app_bt_get_curr_access_mode(), app_ui_in_pairing_mode());
    EARBUDS_TRACE(
        0,
        "[NTT_CASE_CB][PEER] peer OUT_CASE");

    /*
     * 手機已連線，不需回連。
     */
    if (mobile_connected)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] peer OUT, "
            "mobile already connected");

        g_ntt_first_out_reconnect_started = true;
        return;
    }

    /*
     * Peer OUT + Local IN：
     * Peer 明確是 First-Out，
     * Local 明確是 Later-Out。
     */
    if (local_state == NTT_CASE_STATE_IN_CASE)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_FIRST_OUT] peer is first OUT, "
            "local remains IN");

        /*
         * 明確標記本機不是 First-Out。
         */
        g_ntt_local_was_first_out = false;

        g_ntt_first_out_owner = false;
        g_ntt_first_out_role_switch_requested = false;
        g_ntt_first_out_reconnect_started = false;
        g_ntt_first_out_role_check_count = 0;

        ntt_first_out_role_check_stop();
        return;
    }

    /*
     * 雙耳都 OUT。
     */
    if (both_out)
    {
        if (!tws_connected)
        {
            EARBUDS_TRACE(
                0,
                "[NTT_FIRST_OUT] BOTH OUT, "
                "TWS disconnected");

            return;
        }

        /*
         * 本機已確認是 First-Out。
         */
        if (g_ntt_local_was_first_out)
        {
            if (ntt_first_out_is_master())
            {
                EARBUDS_TRACE(
                    3,
                    "[NTT_FIRST_OUT] BOTH OUT peer callback, "
                    "FIRST-OUT already MASTER -> reconnect "
                    "owner=%d started=%d",
                    g_ntt_first_out_owner,
                    g_ntt_first_out_reconnect_started);

                /*
                 * 確保 owner 存在。
                 *
                 * 不要在 duplicate callback 中重新清
                 * reconnect_started。
                 */
                g_ntt_first_out_owner = true;
                g_ntt_first_out_role_switch_requested = false;

                ntt_first_out_role_check_stop();

                /*
                 * Test23-C: started=1 can mean a page is still pending.
                 * Never reset it solely because the ACL is not connected.
                 */
                if (g_ntt_first_out_reconnect_started)
                {
                    EARBUDS_TRACE(0,
                        "[NTT_FIRST_OUT][TEST23C] PEER OUT pending reconnect; no duplicate page");
                }
                else
                {
                    ntt_first_out_start_mobile_reconnect();
                }
            }
            else
            {
                EARBUDS_TRACE(
                    3,
                    "[NTT_FIRST_OUT] BOTH OUT peer callback, "
                    "SLAVE was FIRST-OUT -> continue owner flow "
                    "owner=%d switch=%d started=%d",
                    g_ntt_first_out_owner,
                    g_ntt_first_out_role_switch_requested,
                    g_ntt_first_out_reconnect_started);

                ntt_first_out_take_master_and_reconnect();
            }
        }
        else
        {
            /*
             * 本機是 Later-Out。
             *
             * 不論目前仍是 Master 或已是 Slave，
             * 都不可搶 First-Out reconnect owner。
             */
            EARBUDS_TRACE(
                2,
                "[NTT_FIRST_OUT] BOTH OUT peer callback, "
                "local is LATER-OUT -> no reconnect "
                "role=%d owner=%d",
                ui_role,
                g_ntt_first_out_owner);

            /*
             * Test23-A: the first-out owner can be cleared after the
             * mobile disconnects while the second bud is still IN_CASE.
             * Recover only on the peer OUT transition, by the current
             * Master, and only if no reconnect has already been started.
             */
            EARBUDS_TRACE(9,
                "[NTT_FIRST_OUT][TEST23D] PEER gate master=%d owner=%d started=%d inflight=%d snoop=%d no_record=%d manual=%d exit_block=%d",
                ntt_first_out_is_master(),
                g_ntt_first_out_owner,
                g_ntt_first_out_reconnect_started,
                g_ntt_first_out_reconnect_inflight,
                app_bt_ibrt_has_snoop_link_connected(),
                ntt_first_no_mobile_pair_mode,
                ntt_user_manual_pairing_request,
                pairing_exited_on_out);

            /* Original Test23-C gate retained below for comparison. */
            EARBUDS_TRACE(8,
                "[NTT_FIRST_OUT][TEST23C] PEER gate master=%d owner=%d started=%d snoop=%d no_record=%d manual=%d exit_block=%d",
                ntt_first_out_is_master(),
                g_ntt_first_out_owner,
                g_ntt_first_out_reconnect_started,
                app_bt_ibrt_has_snoop_link_connected(),
                ntt_first_no_mobile_pair_mode,
                ntt_user_manual_pairing_request,
                pairing_exited_on_out);

            if (ntt_first_out_is_master() &&
                !g_ntt_first_out_owner &&
                (!g_ntt_first_out_reconnect_started ||
                 !g_ntt_first_out_reconnect_inflight) &&
                !app_bt_ibrt_has_mobile_link_connected() &&
                !app_bt_ibrt_has_snoop_link_connected() &&
                !ntt_first_no_mobile_pair_mode &&
                !ntt_user_manual_pairing_request &&
                !pairing_exited_on_out)
            {
                EARBUDS_TRACE(0,
                    "[NTT_FIRST_OUT][TEST23D] PEER OUT MASTER recovery (no active page)");
                ntt_first_out_master_recovery("TEST23A_BOTH_OUT_OWNER_LOST");
            }
            else
            {
                ntt_later_out_keep_slave();
            }
        }

        return;
    }

    EARBUDS_TRACE(
        2,
        "[NTT_FIRST_OUT] peer OUT, "
        "unexpected local=%d",
        local_state);
}
