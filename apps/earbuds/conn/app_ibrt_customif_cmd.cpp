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
/*****************************header include********************************/
#include "string.h"
#include "app_tws_ibrt_cmd_handler.h"
#include "app_ibrt_customif_cmd.h"
#ifdef BESUI_APP_EN
#include "app_tota_general.h"
#include "app_tota.h"
#include "nvrecord_extension.h"
#include "nvrecord_env.h"
#if defined(CAPSENSOR_ENABLE)
#if defined(CHIP_BEST1306)
#include "capsensor_driver_best1306.h"
#endif
#if defined(CHIP_BEST1501P)
#include "analog_best1501p.h"
#endif
#endif //#if defined(CAPSENSOR_ENABLE)
#endif

#if defined(SPA_AUDIO_ENABLE)
#include "spa_ext_tws_handler.h"
#endif


#ifdef BESUI_KEY_EN
#include "twsui_key.h"
#endif
#ifdef BESUI_BTMSG_EN
#include "twsui_btmsg.h"
#endif
#if defined(EQ_CUSTOM_APP_EN)
#include "app_bt_stream.h"
#endif

#if 1 //defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
#include "apps.h"
#include "besui_common.h"
#endif
#include "nvrecord_bt.h"
#if defined(BESUI_TWS_EN)
#include "twsui_comm.h"
#endif
#include "bts_tws_if.h"
#include "bts_core_if.h"
#include "app_hfp.h"
#include "app_bt.h"
#include "hw_codec_iir_process.h"
#include "audio_process.h"
#include "nvrecord_bt.h"
#include "nvrecord_env.h"
#include "nvrecord_extension.h"
#include "factory_section.h"
#include "app_bt_stream.h"
#include "app_battery.h"
#include "cmsis.h"

extern "C" uint8_t app_ibrt_if_get_ui_role(void);

extern const IIR_CFG_T * const POSSIBLY_UNUSED audio_eq_cfg_vol_list[VOL_CTRL_EQ_LIST_NUM];
extern "C" uint8_t app_battery_get_percent(void);
/* PMU retention latch; declaration kept local because this target does not export pmu.h to earbuds. */
extern "C" void pmu_ntt_case_closed_latch_set(bool closed);
extern "C" void ntt_battery_notify_0x31(void);

static uint8_t g_tws_peer_battery_level = 0xFF;
static bool g_tws_peer_battery_valid = false;
static uint8_t g_tws_peer_box_battery_level = 0xFF;
static bool g_tws_peer_box_battery_valid = false;

/* HFP balancing follows the role across swaps during a dual OUT_CASE
 * session. A fifth optional byte is carried only when armed; the first
 * four battery fields and the normal synchronization schedule stay intact. */
#define NTT_HFP_BAT_ROLE_ARM_MARKER  0xA5
static bool g_ntt_hfp_battery_role_armed = false;

bool ntt_hfp_battery_role_is_armed(void)
{
    uint32_t lock = int_lock();
    bool armed = g_ntt_hfp_battery_role_armed;
    int_unlock(lock);
    return armed;
}

void ntt_hfp_battery_role_set_armed(bool armed)
{
    uint32_t lock = int_lock();
    bool changed = g_ntt_hfp_battery_role_armed != armed;
    g_ntt_hfp_battery_role_armed = armed;
    int_unlock(lock);
    if (changed)
        EARBUDS_TRACE(1, "[HFP_BAT_ROLE] ARMED=%d", armed);
}

/*
 * APP-only battery filter. Each physical ear owns its own RAM baseline,
 * regardless of UI role. Keep the original raw TWS battery for HFP and
 * role-switch policy; send the APP percentage as a separate extension.
 *
 * Wire format (same APP_TWS_CMD_BATTERY_LEVEL_SYNC):
 * [0] raw percent [1] case percent [2] APP percent [3] flags.
 * Legacy 1/2-byte RX remains supported. New RX always trusts the owner's
 * APP percent, even if its first boot-marked frame was lost.
 */
#define NTT_APP_BAT_FLAG_MAGIC   0xA0
#define NTT_APP_BAT_FLAG_OUT     0x01
#define NTT_APP_BAT_FLAG_BOOT    0x02
#define NTT_APP_BAT_FLAGS_MASK  0xFC

static bool g_ntt_app_bat_enabled = false;
static uint8_t g_ntt_app_bat_last = 0xFF;
static uint32_t g_ntt_app_bat_epoch = 0;
static bool g_ntt_app_bat_boot_log = true;
static bool g_ntt_app_bat_boot_tx = true;
static bool g_ntt_app_bat_force_sync = true;

static uint8_t g_ntt_app_peer_bat_last = 0xFF;
static bool g_ntt_app_peer_bat_fresh = false;

static uint8_t ntt_app_battery_local_apply_internal(uint8_t raw,
                                                   uint8_t *flags,
                                                   uint32_t *epoch)
{
    if (raw > 100)
        return raw;

    uint32_t lock = int_lock();
    bool enabled = g_ntt_app_bat_enabled;
    uint8_t last = g_ntt_app_bat_last;
    bool boot_log = g_ntt_app_bat_boot_log;
    g_ntt_app_bat_boot_log = false;
    uint8_t out = raw;

    if (enabled)
    {
        if (last <= 100 && raw > last)
            out = last;
        g_ntt_app_bat_last = out;
    }
    /* In the disabled state do not keep a discharge-only baseline. */

    if (flags != NULL)
        *flags = NTT_APP_BAT_FLAG_MAGIC |
                 (enabled ? NTT_APP_BAT_FLAG_OUT : 0) |
                 (g_ntt_app_bat_boot_tx ? NTT_APP_BAT_FLAG_BOOT : 0);
    if (epoch != NULL)
        *epoch = g_ntt_app_bat_epoch;
    int_unlock(lock);

    if (boot_log)
        EARBUDS_TRACE(1, "[NTT_BAT_FILTER] BOOT default=OFF current=%u", enabled);
    if (enabled && last == 0xFF)
        EARBUDS_TRACE(1, "[NTT_BAT_FILTER] BASELINE=%u", out);
    else if (enabled && raw > out)
        EARBUDS_TRACE(2, "[NTT_BAT_FILTER] raw=%u report=%u BLOCK_UP", raw, out);
    return out;
}

uint8_t ntt_app_battery_local_apply(uint8_t raw)
{
    return ntt_app_battery_local_apply_internal(raw, NULL, NULL);
}

bool ntt_app_battery_local_filter_enabled(void)
{
    uint32_t lock = int_lock();
    bool enabled = g_ntt_app_bat_enabled;
    int_unlock(lock);
    return enabled;
}

void ntt_app_battery_local_case_confirm(bool in_case)
{
    const bool enable = !in_case;
    uint32_t lock = int_lock();
    const bool changed = (g_ntt_app_bat_enabled != enable);
    if (changed)
    {
        g_ntt_app_bat_enabled = enable;
        g_ntt_app_bat_last = 0xFF;
        ++g_ntt_app_bat_epoch;
    }
    int_unlock(lock);

    /* Repeated contact evidence never resets a running baseline. */
    if (changed)
        EARBUDS_TRACE(2, "[NTT_BAT_FILTER] CONTACT_%s filter=%s baseline=invalid",
                      in_case ? "IN" : "OUT", enable ? "ON" : "OFF");
}

void ntt_app_battery_local_reset_for_shutdown(void)
{
    uint32_t lock = int_lock();
    g_ntt_app_bat_enabled = false;
    g_ntt_app_bat_last = 0xFF;
    ++g_ntt_app_bat_epoch;
    int_unlock(lock);
    EARBUDS_TRACE(0, "[NTT_BAT_FILTER] POWER_OFF charger=1 RESET_LOCAL");
}

uint8_t ntt_app_battery_peer_get(void)
{
    uint32_t lock = int_lock();
    uint8_t level = g_ntt_app_peer_bat_fresh ? g_ntt_app_peer_bat_last : 0xFF;
    int_unlock(lock);
    return level;
}

void ntt_app_battery_peer_link_lost(void)
{
    /* Invalidate freshness only. Never reset a running ear's baseline. */
    uint32_t lock = int_lock();
    g_ntt_app_peer_bat_fresh = false;
    g_ntt_app_bat_force_sync = true;
    int_unlock(lock);
#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
    ntt_low_bat_prompt_peer_rx(0); /* Invalidate peer state, keep local cooldown. */
#endif
}

static void ntt_app_battery_peer_receive(const uint8_t *data, uint16_t length,
                                         uint8_t raw)
{
    bool extended = length >= 4 &&
                    (data[3] & NTT_APP_BAT_FLAGS_MASK) == NTT_APP_BAT_FLAG_MAGIC &&
                    data[2] <= 100;
    if (length > 2 && !extended)
    {
        EARBUDS_TRACE(1, "[NTT_BAT_FILTER] invalid APP extension len=%u", length);
        return;
    }

    uint32_t lock = int_lock();
    uint8_t old = g_ntt_app_peer_bat_last;
    uint8_t out = raw;
    if (extended)
    {
        /* Replace the stale cached value with the peer's authoritative
         * filtered value. No receive-side min() across a peer power cycle. */
        out = data[2];
    }
    else if (old <= 100 && raw > old)
    {
        /* Legacy peer lacks the APP extension: preserve old min policy. */
        out = old;
    }
    g_ntt_app_peer_bat_last = out;
    g_ntt_app_peer_bat_fresh = true;
    int_unlock(lock);

    if (extended && (data[3] & NTT_APP_BAT_FLAG_BOOT))
        EARBUDS_TRACE(2, "[NTT_BAT_FILTER] TWS_RECV_RESET peer old=%u new=%u", old, out);
    EARBUDS_TRACE(3, "[NTT_BAT_FILTER] PEER_APP raw=%u report=%u extended=%u",
                  raw, out, extended);
}

uint8_t getBoxChargerBattery(void);
extern "C" void ntt_color_code_nv_set(uint8_t color);
extern "C" uint8_t ntt_color_code_nv_get(void);
extern void ntt_ble_adv_refresh_data(void);

extern bool ntt_color_code_is_valid(uint8_t color);
#ifdef IBRT
extern "C" bool app_ibrt_middleware_is_ui_slave(void);
#endif
extern "C" void aiwang_box_battery_update_from_tws(uint8_t box_battery);
extern "C" void app_bt_profile_connect_manager_opening_reconnect(void);
extern "C" void ntt_audio_drc_apply_by_eq_index(uint8_t eq_index);
extern void ntt_tws_reconnect_after_mobile_profiles_ready_check(void);
extern uint8_t out_of_case_reconnect;

/*
 * NTT EQ6 TWS command handlers.
 *
 * Forward declarations are required because the
 * TWS command table appears before their definitions.
 */
static void app_ibrt_customif_eq6_mode_cmd_send(uint8_t *p_buff,uint16_t length);
static void app_ibrt_customif_eq6_mode_cmd_receive(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length);
uint8_t app_ibrt_customif_get_tws_peer_battery_level(void)
{
    return g_tws_peer_battery_valid ? g_tws_peer_battery_level : 0xFF;
}

uint8_t app_ibrt_customif_get_tws_peer_box_battery_level(void)
{
    return g_tws_peer_box_battery_valid ? g_tws_peer_box_battery_level : 0xFF;
}

#define NTT_COLOR_CODE_BLACK         0x4B
#define NTT_COLOR_CODE_SILVER_WHITE  0x53
#define NTT_COLOR_CODE_GOLD          0x4E

static bool ntt_color_code_is_valid_local(uint8_t color)
{
    return ((color == NTT_COLOR_CODE_BLACK) ||
            (color == NTT_COLOR_CODE_SILVER_WHITE) ||
            (color == NTT_COLOR_CODE_GOLD));
}

/*
 * 本機韌體版本。
 * 後續版本更新時，這三個值必須一起更新。
 */
static const uint8_t g_ntt_local_fw_version
    [NTT_EARBUD_FW_VERSION_LEN] =
{
    NTT_FW_VER_MAJOR,
    NTT_FW_VER_MINOR,
    NTT_FW_VER_PATCH,
};

/*
 * Peer 韌體版本快取。
 */
static uint8_t g_ntt_peer_fw_version
    [NTT_EARBUD_FW_VERSION_LEN] =
{
    0xFF,
    0xFF,
    0xFF,
};

static bool g_ntt_peer_fw_version_valid = false;

#if defined(IBRT)

/*********************external function declaration*************************/

/*********************internal function declaration*************************/
static void app_ibrt_customif_test1_cmd_send(uint8_t *p_buff, uint16_t length);
static void app_ibrt_customif_test1_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);

static void app_ibrt_customif_test2_cmd_send(uint8_t *p_buff, uint16_t length);
static void app_ibrt_customif_test2_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);
static void app_ibrt_customif_test2_cmd_send_rsp_timeout_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);
static void app_ibrt_customif_test2_cmd_send_rsp_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);
static void app_ibrt_customif_test2_cmd_send_tx_done_handler(uint16_t cmdcode, uint16_t rsp_seq, uint8_t *ptrParam, uint16_t paramLen);

static void app_ibrt_customif_music_eq_cmd_send(uint8_t *p_buff, uint16_t length);
extern "C" void ntt_eq_prompt_preduck_request(void);
extern "C" uint32_t ntt_eq_prompt_schedule_tick(void);
extern "C" void ntt_eq_prompt_preduck_schedule(uint32_t tick);
extern "C" bool ntt_eq_key_schedule_apply(uint8_t preset, uint32_t tick);
extern "C" void ntt_eq_key_cancel_pending(void);
extern "C" void ntt_eq6_sync_from_peer_key(uint8_t enable,
                                               uint8_t original, uint32_t tick);
static void ntt_eq_tws_write_tick(uint8_t *p, uint32_t tick)
{
    p[0] = (uint8_t)tick;
    p[1] = (uint8_t)(tick >> 8);
    p[2] = (uint8_t)(tick >> 16);
    p[3] = (uint8_t)(tick >> 24);
}
static uint32_t ntt_eq_tws_read_tick(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void app_ibrt_customif_music_eq_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);

static void app_ibrt_customif_button_map_cmd_send(uint8_t *p_buff, uint16_t length);
static void app_ibrt_customif_button_map_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);

static void app_ibrt_customif_sync_bt_name_cmd_send(uint8_t *p_buff, uint16_t length);
static void app_ibrt_customif_sync_bt_name_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);

extern "C" bool ntt_eq6_is_active(void);

static void ntt_master_sync_eq_to_peer(void);
static void ntt_master_sync_keymap_to_peer(void);
static void ntt_master_sync_bt_name_to_peer(void);
void ntt_master_sync_all_user_settings_to_peer(void);

static void ntt_case_state_sync_send_handler(uint8_t *p_buff,uint16_t length);
static void ntt_case_state_sync_receive_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length);
static void ntt_key_reconnect_request_send_handler(uint8_t *p_buff,uint16_t length);

static void ntt_key_reconnect_request_receive_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length);

static void app_ibrt_customif_get_peer_fw_version_cmd_send(uint8_t *p_buff,uint16_t length);
static void app_ibrt_customif_get_peer_fw_version_cmd_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length);
static void app_ibrt_customif_get_peer_fw_version_rsp_timeout_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length);
static void app_ibrt_customif_get_peer_fw_version_rsp_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length);
static void app_ibrt_customif_get_peer_fw_version_tx_done_handler(uint16_t cmdcode,uint16_t rsp_seq,uint8_t *ptrParam,uint16_t paramLen);
extern "C" void ntt_fw_version_peer_ready_notify(void);
extern "C" bool ntt_bt_addr_is_tws_peer(const struct bdaddr_t *bdaddr);
extern "C" void ntt_tws_auth_diag_link_check(void);

static void ntt_tws_delete_mobile_record_send(uint8_t *p_buff,uint16_t length)
{
    app_ibrt_send_cmd_without_rsp( APP_TWS_CMD_NTT_DELETE_MOBILE_RECORD,p_buff,length);
}

static void ntt_tws_delete_mobile_record_receive(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length)
{
    (void)rsp_seq;

    if (p_buff == NULL || length != 6)
    {
        EARBUDS_TRACE(0,"[NTT_KEY_MISSING] invalid delete packet length=%u",(unsigned)length);
        return;
    }

    bt_bdaddr_t mobile_addr;

    memcpy(mobile_addr.address, p_buff, 6);
    EARBUDS_TRACE(0,"[NTT_KEY_MISSING] peer delete mobile record");
    DUMP8("%02x ", mobile_addr.address, 6);

    /*
     * Never delete the TWS peer record.
     */
    if (ntt_bt_addr_is_tws_peer(
            (const struct bdaddr_t *)&mobile_addr))
    {
        EARBUDS_TRACE(0,"[NTT_KEY_MISSING] reject TWS peer address");
        return;
    }

    /*
     * Fix5: this command is emitted only for a confirmed mobile
     * BTIF_BEC_MISSING_KEY event. Never erase TWS pairing records.
     */
    btif_device_record_t existing_record;
    if (nv_record_ddbrec_find(&mobile_addr, &existing_record) == BT_STS_SUCCESS)
    {
        bt_status_t result = nv_record_ddbrec_delete(&mobile_addr);
        EARBUDS_TRACE(1,
            "[NTT_KEY_MISSING][FIX5] PEER mobile NV delete result=%d", result);
        nv_record_flash_flush();
    }
    else
    {
        EARBUDS_TRACE(0,
            "[NTT_KEY_MISSING][FIX5] PEER mobile record already absent");
    }
}

#if 1 //def BESUI_TWS_EN
#ifdef BESUI_APP_EN
static void app_ibrt_sync_tota_battery_level(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SEND_TOTA_BATTERY_LEVEL_CMD, p_buff, length);
}
static void app_ibrt_sync_tota_battery_level_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(0,"app_ibrt_sync_tota_battery_level_handler");
    app_tws_sync_battery_2_slave(p_buff, length);
}
static void app_ibrt_sync_tota_battery_level_rsp(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SEND_TOTA_BATTERY_LEVEL_RSP, p_buff, length);
}
static void app_ibrt_sync_tota_battery_level_rsp_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(0,"app_ibrt_sync_tota_battery_level_rsp_handler");
    app_tota_sync_battery_level_rsp_handle(p_buff, length);
}

//----------------------------------------------------------------------------------------------------
void twsui_wear_pp_tx(bool role, uint8_t sta)
{
    if(!bts_tws_if_is_tws_link_connected())
    {
        return;        
    }

	uint8_t param[3] = {0};
    param[0] = TWS_SYNC_WEAR_CTRL;
    param[1] = sta;     //1-in  2-out    
    param[2] = role;    //1-master  0-slave
	tws_ctrl_send_cmd(APP_TWS_CMD_CAPSENSOR_WEAR, param, 3);
	EARBUDS_TRACE(0, "[UITWS]%s sta %d, %d",__func__, sta, role);
}

void app_ibrt_tws_capsensor_wear_tx(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_CAPSENSOR_WEAR, p_buff, length);
}
void app_ibrt_tws_capsensor_wear_rx_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
#ifdef CAPSENSOR_ENABLE
    if(length == 2)
        EARBUDS_TRACE(0,"[%s]= %d, %d", __func__,p_buff[0], p_buff[1]);
    else if(length == 3)
        EARBUDS_TRACE(0,"[%s]= %d, %d, %d", __func__,p_buff[0], p_buff[1], p_buff[2]);
    else if(length == 4)
        EARBUDS_TRACE(0,"[%s]= %d, %d, %d, %d", __func__,p_buff[0], p_buff[1], p_buff[2], p_buff[3]);  
    else if(length == 5)
        EARBUDS_TRACE(0,"[%s]= %d, %d, %d, %d, %d", __func__,p_buff[0], p_buff[1], p_buff[2], p_buff[3], p_buff[4]);  

    nv_record_env_get(&nvrecord_uienv);

    if(p_buff[0] == TWS_SYNC_WEAR_M2S)       //from master set wear onoff
    {
        nvrecord_uienv->inear_left_onoff = p_buff[1];
        nvrecord_uienv->left_status = p_buff[2];
        nvrecord_uienv->inear_right_onoff = p_buff[3];
        nvrecord_uienv->right_status = p_buff[4];
    }
    else if(p_buff[0] == TWS_SYNC_WEAR_S2M) //from slave sync wear dat
    {
        if(bts_tws_if_is_local_left_side())
        {
            nvrecord_uienv->inear_right_onoff = p_buff[1];
            nvrecord_uienv->right_status = p_buff[2];
            uictl.ear_another_sta = nvrecord_uienv->right_status;
        }
        else
        {
            nvrecord_uienv->inear_left_onoff = p_buff[1];
            nvrecord_uienv->left_status = p_buff[2];
            uictl.ear_another_sta = nvrecord_uienv->left_status;
        }
        app_tota_send_inear_status(&p_buff[1], 2);
    }
    else if(p_buff[0] == TWS_SYNC_WEAR_CTRL)
    {
        uicom.wear_peer_sta = p_buff[1];
        if(p_buff[1])   //1-in  2-out
            uictl.ear_another_sta = 2-p_buff[1];
        if(p_buff[2])   //1-master  0-slave
            peer_wear_sta_msg(p_buff[1]);
        return;
    }  
    else if(p_buff[0] == TWS_SYNC_WEAR_PROMPT) //from master set wear prompt onoff
    {
#if defined(WEAR_DETECT_PROMPT_EN)
        nvrecord_uienv->wear_prompt_onoff = p_buff[1];
        nv_record_env_set(nvrecord_uienv);
        return;
#endif
    }

    nv_record_env_set(nvrecord_uienv);

    EARBUDS_TRACE(0,"[%s], left = %d, %d", __func__, nvrecord_uienv->inear_left_onoff, nvrecord_uienv->left_status);
    EARBUDS_TRACE(0,"[%s], right = %d, %d", __func__, nvrecord_uienv->inear_right_onoff, nvrecord_uienv->right_status); 
#endif
}
//----------------------------------------------------------------------------------------------------
#endif

void ntt_master_sync_all_user_settings_to_peer(void)
{
#ifdef IBRT
    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC] skip, tws not connected");
        return;
    }

    EARBUDS_TRACE(0, "[NTT_USER_SYNC] sync all settings to peer");

    ntt_master_sync_eq_to_peer();
    ntt_master_sync_keymap_to_peer();
    ntt_master_sync_bt_name_to_peer();
#endif
}

static void ntt_master_sync_eq_to_peer(void)
{
    struct nvrecord_env_t *nvrecord_env = NULL;
    uint8_t eq_index = 0;

    nv_record_env_get(&nvrecord_env);

    if (nvrecord_env == NULL)
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC][EQ] nvrecord_env null");
        return;
    }

    eq_index = nvrecord_env->eq_index_data;

    if (eq_index > 5)
    {
        EARBUDS_TRACE(1, "[NTT_USER_SYNC][EQ] invalid eq_index=%d, force 0", eq_index);
        eq_index = 0;
        nvrecord_env->eq_index_data = eq_index;
        nv_record_env_set(nvrecord_env);
    }

    EARBUDS_TRACE(1,
        "[NTT_USER_SYNC][EQ] send music eq_index=%d",
        eq_index);

    app_ibrt_customif_cmd_sync_music_eq(eq_index);

    if (ntt_eq6_is_active())
    {
        app_ibrt_customif_cmd_sync_eq6_mode(1,eq_index);
    }
    else
    {
        app_ibrt_customif_cmd_sync_eq6_mode(0,eq_index);
    }
}

static void ntt_master_sync_keymap_to_peer(void)
{
    struct nvrecord_env_t *nvrecord_env = NULL;
    nv_record_env_get(&nvrecord_env);

    if (nvrecord_env == NULL)
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC][KEYMAP] nvrecord_env null");
        return;
    }

    uint8_t key_num = nvrecord_env->key_map_number;

    if (key_num > 21)
    {
        key_num = 21;
    }

    uint8_t data[1 + 21 * 2] = {0};

    data[0] = key_num;

    for (uint8_t i = 0; i < key_num; i++)
    {
        data[i * 2 + 1] = nvrecord_env->key_map_action[i];
        data[i * 2 + 2] = nvrecord_env->key_map_func[i];
    }

    EARBUDS_TRACE(1, "[NTT_USER_SYNC][KEYMAP] count=%d", key_num);

    tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_BUTTON_MAP, data, 1 + key_num * 2);
}

static void ntt_master_sync_bt_name_to_peer(void)
{
    uint8_t *name = factory_section_get_bt_name();

    if (name == NULL)
    {
        EARBUDS_TRACE(0, "[NTT_USER_SYNC][NAME] name null");
        return;
    }

    uint8_t len = strlen((char *)name) + 1;

    if (len > 49)
    {
        len = 49;
    }

    EARBUDS_TRACE(1, "[NTT_USER_SYNC][NAME] len=%d", len);

    app_ibrt_customif_cmd_sync_bt_name(name, len);
}

#ifdef ALGO_INFO_SYNC_EN
void algo_send_request(uint32_t message_id, uint32_t param0, uint32_t param1, uint32_t param2, uint32_t param3, uint32_t ptr);
static void app_ibrt_customif_sync_eq(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_EQ, p_buff, length);
}

static void app_ibrt_customif_sync_eq_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(3, "[UITWS][%s]rsp_seq = %d length = %d", __func__, rsp_seq, length);
	DUMP8("%02x ",p_buff,length);

#ifdef EQ_SET_CUSTOMER_EN
#if defined(EQ_CUSTOM_APP_EN)
    if(p_buff[2] == 0xFF && length>=10)
    {
        // struct nvrecord_uienv_t *nvrecord_uienv;
        nv_record_env_get(&nvrecord_uienv);

        nvrecord_uienv->eq_onoff = p_buff[1]; //off
        nvrecord_uienv->eq_mode = p_buff[2];
        memcpy(nvrecord_uienv->eq_custom, p_buff+3, EQBAND_NUM);
        nv_record_env_set(nvrecord_uienv);
        
        EARBUDS_TRACE(0, "[UIEQ]%s, eq_custom =", __func__);
        DUMP8("%d ", nvrecord_uienv->eq_custom, EQBAND_NUM);
    
#if defined(ALGO_INFO_SYNC_EN)
        algo_send_request(ALGO_ID_EQ_CUSTOM, ALGO_ON, 0xFF, 0, 0, 0);
#endif
    }
    else
#endif
    {
        algo_send_request(ALGO_ID_EQ, p_buff[1], p_buff[2], 0, 0, 0);        
    }
#endif
}

static void app_ibrt_customif_sync_besspa(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_BESSPA, p_buff, length);
}

static void app_ibrt_customif_sync_besspa_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(3, "[UITWS][%s]rsp_seq = %d length = %d", __func__, rsp_seq, length);
	DUMP8("%02x ",p_buff,length);
#ifdef BESSPA_ONOFF_EN
    algo_send_request(ALGO_ID_BESSPA, p_buff[1], 0, 0, 0, 0);
#endif
}
static void app_ibrt_customif_sync_dolby(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_DOLBY, p_buff, length);
}

static void app_ibrt_customif_sync_dolby_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(3, "[UITWS][%s]rsp_seq = %d length = %d", __func__, rsp_seq, length);
	DUMP8("%02x ",p_buff,length);
#ifdef DOLBY_AUDIO_ENABLE
    algo_send_request(ALGO_ID_DOLBY, p_buff[1], p_buff[2], 0, 0, 0);
#endif
}
#endif //#ifdef ALGO_INFO_SYNC_EN

#if defined(OTA_BOOT_SYNC_EN)
static void app_ibrt_customif_sync_otaboot(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_OTABOOT, p_buff, length);
}

static void app_ibrt_customif_sync_otaboot_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(3, "[UITWS][%s]rsp_seq = %d length = %d", __func__, rsp_seq, length);
	DUMP8("%02x ",p_buff,length);
    if(p_buff[0] == 0x01)
    {
#ifdef BESUI_KEY_EN
        uictl.tws_recv_otaboot_flag = 1;
        app_key_gui_to_otaboot_or_single(1, 0);
#endif
    }
}
#endif

static void app_ibrt_customif_sync_something(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_SOMETHING, p_buff, length);
}


static void app_ibrt_customif_sync_something_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(3, "[UITWS][%s]rsp_seq = %d length = %d", __func__, rsp_seq, length);
	DUMP8("%02x ",p_buff,length);

#ifdef  BESUI_TWS_EN
    if(p_buff[0] == USER_TWS_CMD_ENTER_PAIRMODE)
    {
        besui_bt_msg_put(SLAVE_ENTER_PAIRMODE_EVENT, 0xff, BT_DEVICE_NUM);
    }
    else if(p_buff[0] == USER_TWS_CMD_SLAVE_LINKLOSS)
    {
        besui_bt_msg_put(SLAVE_LINKLOSS_EVENT, 0xff, BT_DEVICE_NUM);
    }
#endif

#ifdef USER_APP_BLE_DIS_EN    
    else if(p_buff[0] == USER_TWS_CMD_RANDOM)
    {
        memcpy((uint8_t *)(uictl.random_peer), (uint8_t *)(p_buff+1), 2);
        //app_tota_switch_role_to_app();
    }
#endif
#ifdef BES_NULTRON_EN    
    else if(p_buff[0] == USER_TWS_CMD_CLEAR_PHONE_NV)
    {
        besui_bt_msg_put(BT_MSG_SOMETHING_EVENT, USER_MSG_CMD_CLEAR_PHONE_NV, 0);
    }
#endif
#ifdef APP_TEST_EN
    else if(p_buff[0] == USER_TWS_CMD_TEST_EQTUNE)
    {
        besui_bt_msg_put(BT_MSG_SOMETHING_EVENT, USER_MSG_CMD_TEST_EQTUNE, 0);
#ifdef SPP_DEBUG_TOOL
	    EARBUDS_TRACE(0, "[EQTUNE][%s]USER_TWS_CMD_TEST_EQTUNE", __func__);
        DUMP8("%02X ", p_buff, length);
        
        uint16_t dataLen = length-1;
        extern bool app_spp_debug_cmd_check(uint8_t *cmd, uint16_t len);
        extern uint8_t *app_spp_debug_cmd_process(uint8_t *cmd, uint16_t len, uint16_t *out_len);
        if (app_spp_debug_cmd_check(p_buff+1, dataLen)) {
            TOTA_LOG_DBG(1,"[EQTUNE]rx = %d", dataLen);
            TOTA_LOG_DUMP("%02X ", p_buff+1, dataLen);
            // uint8_t *ret_buf = 
            app_spp_debug_cmd_process(p_buff+1, dataLen, &dataLen);
            // if (ret_buf != NULL) {
            //     bt_spp_write(param->spp_chan->rfcomm_handle, ret_buf, dataLen);
            // }
            EARBUDS_TRACE(0, "[%s] Bypass TOTA.", __func__);
            // return 0;
        }
#endif
    }
#endif
}

void app_ibrt_customif_cmd_sync_poweroff_shutdown(bool poweroff_flag)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_poweroff_shutdown[1];
	cmd_sync_poweroff_shutdown[0] = poweroff_flag;
	EARBUDS_TRACE(2, "[UITWS]%s poweroff_flag %d",__func__, poweroff_flag);
	tws_ctrl_send_cmd(APP_TWS_CMD_POWEROFF_SHUTDOWN_SYNC, cmd_sync_poweroff_shutdown, 1);
}

static void app_ibrt_customif_sync_poweroff_shutdown_send(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_POWEROFF_SHUTDOWN_SYNC, p_buff, length);
}

static void app_ibrt_customif_sync_poweroff_shutdown_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(1, "[UITWS]%s", __func__);
	EARBUDS_TRACE(2, "[UITWS]rsp_seq = %d length = %d", rsp_seq, length);
	DUMP8("%02x ",p_buff,length);

    if (length == 0 || p_buff == NULL)
    {
        EARBUDS_TRACE(0, "[NTT_AUTO_POWEROFF][PEER] invalid shutdown sync");
        return;
    }

    if (p_buff[0])
    {
        /*
         * The peer may receive the 5-minute auto-poweroff sync without
         * receiving CMD_POWER_OFF (0x06) from the charging case.
         * Preserve the case-closed shutdown latch only when the local
         * charger still confirms POGO contact. Otherwise leave the
         * case-open reset protection unchanged.
         */
        const enum APP_BATTERY_CHARGER_T charger =
            (enum APP_BATTERY_CHARGER_T)app_battery_charger_indication_open();

        if (charger == APP_BATTERY_CHARGER_PLUGIN)
        {
            pmu_ntt_case_closed_latch_set(true);
            EARBUDS_TRACE(0, "[NTT_AUTO_POWEROFF][PEER] charger=PLUGIN latch=1");
        }
        else
        {
            EARBUDS_TRACE(0, "[NTT_AUTO_POWEROFF][PEER] charger=PLUGOUT latch unchanged");
        }

#ifdef BESUI_TWS_EN
        uictl.shutdown_type = SHUTDOWN_SYNC_PEER;
#endif
        app_shutdown();
    }
}

/*
 * NTT TWS Battery Synchronization
 *
 * Normal:
 *   Synchronize on battery/box changes.
 *
 * Force:
 *   Synchronize after TWS reconnect.
 *
 * Only send valid 0~100% battery data.
 */

static void ntt_tws_battery_sync_internal(uint8_t current_level,bool force)
{
    static uint32_t s_last_sync_ms = 0;
    static uint8_t s_last_level = 0xFF;
    static uint8_t s_last_box_level = 0xFF;
    static uint32_t s_last_app_epoch = 0;
    static uint8_t s_last_app_level = 0xFF;

    /*
     * Update this ear's APP history even when it is the Master or when
     * TWS is offline. The same history survives a later UI role swap.
     * Use the same rounded percentage as the local BLE report.
     */
    uint8_t app_level = 0xFF;
    uint8_t app_flags = 0;
    uint32_t app_epoch = 0;
    if (app_battery_is_measurement_valid() && current_level <= 100)
        app_level = ntt_app_battery_local_apply_internal(
            app_battery_get_app_percent(), &app_flags, &app_epoch);

    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(0,"[BAT_SYNC][TX] skip: TWS disconnected");
        return;
    }

    if (app_ibrt_if_get_ui_role() != TWS_UI_SLAVE)
    {
        return;
    }

    /*
     * Never send boot default battery level.
     */
    if (!app_battery_is_measurement_valid() || app_level > 100)
    {
        EARBUDS_TRACE(0,"[BAT_SYNC][TX] skip: ADC not ready");
        return;
    }

    /*
     * Battery percentage must be 0~100.
     */
    if (current_level > 100)
    {
        EARBUDS_TRACE(1,"[BAT_SYNC][TX] invalid percent=%d",current_level);
        return;
    }

    uint8_t box_level = getBoxChargerBattery();
    uint32_t now_ms = GET_CURRENT_MS();

    /*
     * Keep original 120-second duplicate suppression.
     * Force synchronization bypasses this condition.
     */
    uint32_t lock = int_lock();
    bool pending = g_ntt_app_bat_force_sync || g_ntt_app_bat_boot_tx;
    int_unlock(lock);
    if (!force && !pending && s_last_level == current_level &&
        s_last_box_level == box_level && s_last_app_epoch == app_epoch &&
        s_last_app_level == app_level &&
        ((now_ms - s_last_sync_ms) < 120000))
    {
        EARBUDS_TRACE(1,"[BAT_SYNC][TX] duplicate skip=%d",current_level);
        return;
    }

    uint8_t cmd_sync_battery_level[5];
    uint16_t payload_length = 4;

    cmd_sync_battery_level[0] = current_level;
    cmd_sync_battery_level[1] = box_level;
    cmd_sync_battery_level[2] = app_level;
    cmd_sync_battery_level[3] = app_flags;
    if (ntt_hfp_battery_role_is_armed() && ntt_case_state_are_both_out())
    {
        cmd_sync_battery_level[4] = NTT_HFP_BAT_ROLE_ARM_MARKER;
        payload_length = 5;
        EARBUDS_TRACE(0, "[HFP_BAT_ROLE] TWS TX armed");
    }

    EARBUDS_TRACE(4,"[BAT_SYNC][TX] percent=%d box=%d force=%d role=%d",
        current_level,
        box_level,
        force,
        app_ibrt_if_get_ui_role());

    EARBUDS_TRACE(4,"[NTT_BAT_DIAG][TX] role=%u battery=%u box=%u force=%u",
        (unsigned)app_ibrt_if_get_ui_role(),(unsigned)current_level,(unsigned)box_level,(unsigned)force);

    tws_ctrl_send_cmd(APP_TWS_CMD_BATTERY_LEVEL_SYNC,cmd_sync_battery_level,payload_length);

    s_last_level = current_level;
    s_last_box_level = box_level;
    s_last_app_epoch = app_epoch;
    s_last_app_level = app_level;
    s_last_sync_ms = now_ms;
}

/*
 * Original API: keep all existing callers.
 */
void app_ibrt_customif_cmd_sync_battery_level(uint8_t current_level)
{
    ntt_tws_battery_sync_internal(current_level,false);
}

/*
 * New API: force synchronization after TWS connected.
 */
void app_ibrt_customif_cmd_sync_battery_level_force(uint8_t current_level)
{
    ntt_tws_battery_sync_internal(current_level,true);
}

static void app_ibrt_customif_sync_battery_level_send(uint8_t *p_buff,uint16_t length)
{
    if ((p_buff == NULL) || (length < 2))
    {
        EARBUDS_TRACE(1,"[BAT_SYNC][SEND] invalid data, length=%u",length);
        return;
    }

    DUMP8("[BAT_SYNC][SEND] raw data: ",p_buff,length);

    uint8_t ear_battery = p_buff[0];

    uint8_t box_battery = p_buff[1];

    EARBUDS_TRACE(3,"[BAT_SYNC][SEND] ear=%u%% box=%u%% length=%u",ear_battery,box_battery,length);

    bool extended = length >= 4 &&
        (p_buff[3] & NTT_APP_BAT_FLAGS_MASK) == NTT_APP_BAT_FLAG_MAGIC;
    bool boot = extended && (p_buff[3] & NTT_APP_BAT_FLAG_BOOT);
    uint8_t app_level = extended ? p_buff[2] : 0xFF;
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_BATTERY_LEVEL_SYNC,p_buff,length);

    if (extended)
    {
        uint32_t lock = int_lock();
        g_ntt_app_bat_force_sync = false;
        if (boot)
            g_ntt_app_bat_boot_tx = false;
        int_unlock(lock);
        if (boot)
            EARBUDS_TRACE(1, "[NTT_BAT_FILTER] TWS_SEND_RESET app=%u", app_level);
    }

    EARBUDS_TRACE(1,"[BAT_SYNC][SEND] APP_TWS_CMD_BATTERY_LEVEL_SYNC sent, length=%u",length);
}

uint8_t earbuds_get_profile_conn_num(void)
{
    uint8_t conn_cnt = 0;
    if(app_bt_get_device(BT_DEVICE_ID_1)->profile_mgr.profile_connected)
        conn_cnt ++;
    if(app_bt_get_device(BT_DEVICE_ID_2)->profile_mgr.profile_connected)
        conn_cnt ++;
    EARBUDS_TRACE(0,"%s, conn_cnt = %d", __func__, conn_cnt);

    return conn_cnt;
}

void app_tws_battery_update(bool tws_connect_flag)
{
    uint8_t conn_devices = earbuds_get_profile_conn_num();
    EARBUDS_TRACE(1,"%s tws_connect_flag %d %d ", __func__, tws_connect_flag, conn_devices);


    app_hfp_battery_report_reset(BT_DEVICE_ID_1);
#if (BT_DEVICE_NUM > 1)
    app_hfp_battery_report_reset(BT_DEVICE_ID_2);
#endif

#ifdef  BESUI_TWS_EN
    uint8_t level = 0;
    if(tws_connect_flag)
    {
        if((bts_tws_if_is_tws_link_connected())&&(TWS_UI_MASTER == app_ibrt_if_get_ui_role())&&(conn_devices > 0))
        {
            level = app_battery_level_compare();
            EARBUDS_TRACE(0,"[NTT_BAT][09_TWS_HFP_UPDATE] level=%d conn=%d",level, conn_devices);
            app_hfp_set_battery_level(level);
        }
    }
    else
    {
        if(conn_devices > 0)
        {
            level = twsui_get_bat_level();
            app_hfp_set_battery_level(level);
        }
    }
#else
    EARBUDS_TRACE(1,"%s not impletement!!! ", __func__);
#endif

}

//static bool battery_sync_echo_guard = false;
static void app_ibrt_customif_sync_battery_level_send_handler(
    uint16_t rsp_seq,
    uint8_t *p_buff,
    uint16_t length)
{
    uint8_t peer_raw = 0xFF;
    uint8_t peer_percent = 0xFF;
    uint8_t peer_box_raw = 0xFF;
    uint8_t role = app_ibrt_if_get_ui_role();

    (void)rsp_seq;

    if ((p_buff == NULL) || (length < 1))
    {
        EARBUDS_TRACE(1,
                      "[BAT_SYNC][RECV] invalid payload length=%u",
                      length);
        return;
    }

    peer_raw = p_buff[0];

    if (length > 1)
    {
        peer_box_raw = p_buff[1];
    }

    /*
     * TWS battery payload uses a direct percentage.
     * Values from 0 to 100 represent 0% to 100%.
     */
    if (peer_raw <= 100)
    {
        peer_percent = peer_raw;
    }
    else
    {
        EARBUDS_TRACE(2,
                      "[BAT_SYNC][RECV] invalid peer battery raw=0x%02X length=%u",
                      peer_raw,
                      length);
        return;
    }

    EARBUDS_TRACE(4,
                  "[BAT_SYNC][RECV] role=%u raw=%u percent=%u box=%u",
                  role,
                  peer_raw,
                  peer_percent,
                  peer_box_raw);

    if (role != TWS_UI_MASTER)
    {
        return;
    }

    EARBUDS_TRACE(4,"[NTT_BAT_DIAG][RX] role=%u old_peer=%u new_peer=%u box=%u",
        (unsigned)role,(unsigned)app_ibrt_customif_get_tws_peer_battery_level(),
        (unsigned)peer_percent,(unsigned)peer_box_raw);

    /* Update APP history before the existing 0x31 Notify. Raw peer
     * percentage below is intentionally unchanged for non-APP users. */
    ntt_app_battery_peer_receive(p_buff, length, peer_percent);

    g_tws_peer_battery_level = peer_percent;
    g_tws_peer_battery_valid = true;

    /* Old 1/2/4-byte packets remain valid. Only a well-formed armed
     * extension can carry the balance session to the new Master. */
    if (length == 5 &&
        (p_buff[3] & NTT_APP_BAT_FLAGS_MASK) == NTT_APP_BAT_FLAG_MAGIC &&
        p_buff[2] <= 100 && p_buff[4] == NTT_HFP_BAT_ROLE_ARM_MARKER &&
        bts_tws_if_is_tws_link_connected() && ntt_case_state_are_both_out())
    {
        ntt_hfp_battery_role_set_armed(true);
        EARBUDS_TRACE(0, "[HFP_BAT_ROLE] TWS RX armed");
    }

    EARBUDS_TRACE(0,"[NTT_BAT][08_TWS_PEER_READY] peer=%d box=%d role=%d",
        g_tws_peer_battery_level,
        g_tws_peer_box_battery_level,
        role);

    if (peer_box_raw <= 100)
    {
        g_tws_peer_box_battery_level = peer_box_raw;
        g_tws_peer_box_battery_valid = true;

        /*
        * Peer has fresh CASE battery data.
        * Update Master's local canonical CASE battery.
        */
        aiwang_box_battery_update_from_tws(peer_box_raw);

        EARBUDS_TRACE(1,
                    "[BAT_SYNC][CASE_UPDATE] peer box=%u%% -> local cache",
                    peer_box_raw);
    }
    else
    {
        g_tws_peer_box_battery_level = 0xFF;
        g_tws_peer_box_battery_valid = false;
    }

    EARBUDS_TRACE(4,
                  "[BAT_SYNC][MASTER_SAVE_PEER] ear=%u valid=%u box=%u box_valid=%u",
                  g_tws_peer_battery_level,
                  g_tws_peer_battery_valid,
                  g_tws_peer_box_battery_level,
                  g_tws_peer_box_battery_valid);

#ifdef BESUI_TWS_EN
    set_tws_peer_battery_percent(peer_percent);
    app_battery_set_other_battery_level(peer_percent);
    app_tws_battery_update(true);
#endif

    EARBUDS_TRACE(0,"[BAT31][TWS_SYNC_READY] peer=%d box=%d",g_tws_peer_battery_level,g_tws_peer_box_battery_level);
    ntt_battery_notify_0x31();
}

#ifdef BESUI_GAME_EN
void app_ibrt_customif_cmd_sync_game_mode(bool switch_game_flag, uint8_t need_set_ame_mode)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_game_mode[2];
	cmd_sync_game_mode[0] = switch_game_flag;
    cmd_sync_game_mode[1] = need_set_ame_mode;
	EARBUDS_TRACE(2, "[UITWS]%s switch_game_flag %d %d",__func__, switch_game_flag, need_set_ame_mode);
	tws_ctrl_send_cmd(APP_TWS_CMD_SWITCH_GAME_MODE_SYNC, cmd_sync_game_mode, 2);
}

static void app_ibrt_customif_sync_game_mode_send(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SWITCH_GAME_MODE_SYNC, p_buff, length);
}

static void app_ibrt_customif_sync_game_mode_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(1, "[UITWS]%s", __func__);
	EARBUDS_TRACE(2, "[UITWS]rsp_seq = %d length = %d", rsp_seq, length);
	DUMP8("%02x ",p_buff,length);
    besui_gamemode_key_switch(p_buff[0], p_buff[1], true);
}
#endif

void app_ibrt_customif_cmd_sync_led_mode(uint8_t led_mode, uint8_t call_status)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_led_mode[2];
	
	cmd_sync_led_mode[0] = led_mode;
    cmd_sync_led_mode[1] = call_status;


	EARBUDS_TRACE(2, "[UITWS]%s led_mode %d %d",__func__, led_mode, call_status);

	tws_ctrl_send_cmd(APP_TWS_CMD_SWITCH_LED_MODE_SYNC, cmd_sync_led_mode, 2);
}

static void app_ibrt_customif_sync_led_mode_send(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SWITCH_LED_MODE_SYNC, p_buff, length);
}

static void app_ibrt_customif_sync_led_mode_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(1, "[UITWS]%s", __func__);
	EARBUDS_TRACE(2, "[UITWS]rsp_seq = %d length = %d", rsp_seq, length);
	DUMP8("%02x ",p_buff,length);

#ifdef  BESUI_TWS_EN
    app_tws_set_ledsta_call_slave_process(p_buff[0], p_buff[1]);
#endif

}

void app_ibrt_customif_cmd_sync_btaddr(uint8_t *cur_btaddr)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_btaddr[6];
    uint8_t i = 0;
	
    for(i = 0; i < 6; i++)
    {
        cmd_sync_btaddr[i] = cur_btaddr[i];
    }

	EARBUDS_TRACE(0, "[UITWS]%s",__func__);

	tws_ctrl_send_cmd(APP_TWS_CMD_BTADDR_SYNC, cmd_sync_btaddr, 6);
}

static void app_ibrt_customif_sync_btaddr_send(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_BTADDR_SYNC, p_buff, length);
}

static void app_ibrt_customif_sync_btaddr_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(1, "[UITWS]%s", __func__);
	EARBUDS_TRACE(2, "[UITWS]rsp_seq = %d length = %d", rsp_seq, length);
	DUMP8("%02x ",p_buff,length);

#ifdef  BESUI_TWS_EN
    app_common_store_twsaddrto_nv_flash(p_buff);
#endif

}


void app_ibrt_customif_cmd_sync_clear_pairlist(bool clear_tws, bool clear_phone)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_clear_pairlist[2];
    cmd_sync_clear_pairlist[0] = clear_tws;
    cmd_sync_clear_pairlist[1] = clear_phone;
	EARBUDS_TRACE(0, "[UITWS]%s clear_tws %d clear_phone %d",__func__, clear_tws, clear_phone);
	tws_ctrl_send_cmd(APP_TWS_CMD_CLEAR_PIARLIST_SYNC, cmd_sync_clear_pairlist, 2);
}

static void app_ibrt_customif_sync_clear_pairlist_send(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_CLEAR_PIARLIST_SYNC, p_buff, length);
}

static void app_ibrt_customif_sync_clear_pairlist_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(1, "[UITWS]%s", __func__);
	EARBUDS_TRACE(2, "[UITWS]rsp_seq = %d length = %d", rsp_seq, length);
	DUMP8("%02x ",p_buff,length);

#ifdef  BESUI_TWS_EN
    app_common_clear_pairlist_process(p_buff[0], p_buff[1], true, false);
#endif

}

void app_ibrt_customif_cmd_sync_space_audio_status(bool switch_flag, uint8_t current_status)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t param[2];
    param[0] = switch_flag;
    param[1] = current_status;
	EARBUDS_TRACE(0, "[UITWS]%s switch_flag%d current_status %d",__func__, switch_flag, current_status);
	tws_ctrl_send_cmd(APP_TWS_CMD_SPACE_AUDIO_SYNC_STATUS, param, 2);
}

static void app_ibrt_customif_sync_space_audio_status_send(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SPACE_AUDIO_SYNC_STATUS, p_buff, length);
}

static void app_ibrt_customif_sync_space_audio_status_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	EARBUDS_TRACE(1, "[UITWS]%s", __func__);
	EARBUDS_TRACE(2, "[UITWS]rsp_seq = %d length = %d", rsp_seq, length);
	DUMP8("%02x ",p_buff,length);
}

void app_ibrt_customif_cmd_sync_set_reconnect_status(uint8_t device_id, uint8_t recon_status)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_set_reconnect_status[2];
    cmd_sync_set_reconnect_status[0] = device_id;
    cmd_sync_set_reconnect_status[1] = recon_status;
	EARBUDS_TRACE(0, "[UITWS]%s device_id%d recon_status %d",__func__, device_id, recon_status);
	tws_ctrl_send_cmd(APP_TWS_CMD_SET_OPENRECONNET_STATUS, cmd_sync_set_reconnect_status, 2);
}

void app_ibrt_customif_cmd_sync_music_eq(uint8_t index)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

    /* Fix10: APP/boot EQ sync does not schedule fade. */
    uint8_t cmd_sync_music_eq[1] = {index};
    EARBUDS_TRACE(0, "[NTT_EQ_FIX10] APP_EQ_TX index=%u no_fade", (unsigned)index);
    tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_MUSIC_EQ, cmd_sync_music_eq,
                      sizeof(cmd_sync_music_eq));
}

/* Key-only wire format: legacy payload plus common fade tick and 0xA6
 * marker. APP and boot resync continue using legacy functions unchanged.
 */
extern "C" void app_ibrt_customif_cmd_sync_music_eq_key(uint8_t index, uint32_t tick)
{
    if (!bts_tws_if_is_tws_link_connected()) return;
    uint8_t payload[6] = {index, 0, 0, 0, 0, 0xA6};
    ntt_eq_tws_write_tick(&payload[1], tick);
    tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_MUSIC_EQ, payload, sizeof(payload));
}
extern "C" void app_ibrt_customif_cmd_sync_eq6_mode_key(uint8_t enable,
                                               uint8_t original, uint32_t tick)
{
    if (!bts_tws_if_is_tws_link_connected()) return;
    uint8_t payload[7] = {enable, original, 0, 0, 0, 0, 0xA6};
    ntt_eq_tws_write_tick(&payload[2], tick);
    tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_EQ6_MODE, payload, sizeof(payload));
}
void app_ibrt_customif_cmd_sync_eq6_mode(uint8_t enable,uint8_t original_eq_index)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

    /* Fix10: APP EQ6 ON/OFF is immediate; key uses 0xA6 tick. */
    uint8_t payload[2] = {enable, original_eq_index};
    EARBUDS_TRACE(0, "[NTT_EQ_FIX10] APP_EQ6_TX enable=%u original=%u no_fade",
                  (unsigned)enable, (unsigned)original_eq_index);
    tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_EQ6_MODE, payload, sizeof(payload));
}

void app_ibrt_customif_cmd_sync_button_map(uint8_t *p_buff, uint16_t length)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_button_map[50] = {0};
	memcpy(cmd_sync_button_map,p_buff,length);
	
	EARBUDS_TRACE(0, "[UITWS]%s index %d ",__func__, length);
	tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_BUTTON_MAP, cmd_sync_button_map, length);
}

static void app_ibrt_customif_sync_set_reconnect_status_send(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SET_OPENRECONNET_STATUS, p_buff, length);
}

static void app_ibrt_customif_sync_set_reconnect_status_send_handler(uint16_t rsp_seq,
                                                                     uint8_t *p_buff,
                                                                     uint16_t length)
{
    uint8_t device_id = 0;
    uint8_t recon_status = 0;

    EARBUDS_TRACE(1, "[UITWS]%s", __func__);
    EARBUDS_TRACE(2, "[UITWS]rsp_seq = %d length = %d", rsp_seq, length);
    DUMP8("%02x ", p_buff, length);

    if (length < 2)
    {
        EARBUDS_TRACE(1,
            "[NTT_RECONNECT_SYNC] invalid length=%d",
            length);
        return;
    }

    device_id = p_buff[0];
    recon_status = p_buff[1];

#ifdef BESUI_TWS_EN
    app_bt_mobile_set_openreconnect_info(device_id, recon_status, false);
#endif

#ifdef IBRT
if (recon_status == 1)
{
    uint8_t ui_role = app_ibrt_if_get_ui_role();

    /*
     * Sync reconnect status only.
     *
     * Slave must NOT independently start mobile reconnect.
     * Mobile links are owned by the current Master and
     * propagated to Slave through IBRT/snoop.
     */
    if (ui_role == TWS_UI_SLAVE)
    {
        EARBUDS_TRACE(2,"[NTT_RECONNECT_SYNC] slave recv reconnect status dev=%d status=%d, do not reconnect",device_id,recon_status);
    }
    else
    {
        EARBUDS_TRACE(2,"[NTT_RECONNECT_SYNC] master recv reconnect status dev=%d status=%d",device_id,recon_status);
    }
}
#endif
}

void app_ibrt_customif_cmd_sync_color_code(uint8_t color_code)
{
    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(0, "[COLOR_SYNC][TX] skip, tws not connected color=0x%02X", color_code);
        return;
    }

    if (!ntt_color_code_is_valid_local(color_code))
    {
        EARBUDS_TRACE(0, "[COLOR_SYNC][TX] invalid color=0x%02X", color_code);
        return;
    }

    EARBUDS_TRACE(0, "[COLOR_SYNC][TX] color=0x%02X", color_code);

    tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_COLOR_CODE,
                      &color_code,
                      sizeof(color_code));
}

static void app_ibrt_customif_sync_color_code_send(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_COLOR_CODE, p_buff, length);
}

static void app_ibrt_customif_sync_color_code_received_handler(uint16_t rsp_seq,
                                                               uint8_t *p_buff,
                                                               uint16_t length)
{
    if ((p_buff == NULL) || (length < 1))
    {
        EARBUDS_TRACE(0, "[COLOR_SYNC][RX] invalid len=%d", length);
        return;
    }

    uint8_t color_code = p_buff[0];

    if (!ntt_color_code_is_valid_local(color_code))
    {
        EARBUDS_TRACE(0, "[COLOR_SYNC][RX] invalid color=0x%02X", color_code);
        return;
    }

    EARBUDS_TRACE(0, "[COLOR_SYNC][RX] color=0x%02X", color_code);

    ntt_color_code_nv_set(color_code);
    ntt_ble_adv_refresh_data();
}

#if defined(USER_IMU_SENSORHUB_EN)
static void imu_data_send_handler(uint8_t *p_buff, uint16_t length)
{
	app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_IMU_TX, p_buff, length);
}

static void imu_data_rcv_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
	// EARBUDS_TRACE(1, "[UIIMU]%s", __func__);
	// EARBUDS_TRACE(2, "[UIIMU]rsp_seq = %d length = %d", rsp_seq, length);
	// DUMP8("%02x ",p_buff,length);

    uictl.imu_buf[0] = (p_buff[0]<<24) | (p_buff[1]<<16) | (p_buff[2]<<8)  | (p_buff[3]<<0);
    uictl.imu_buf[1] = (p_buff[4]<<24) | (p_buff[5]<<16) | (p_buff[6]<<8)  | (p_buff[7]<<0);
    uictl.imu_buf[2] = (p_buff[8]<<24) | (p_buff[9]<<16) | (p_buff[10]<<8) | (p_buff[11]<<0);

    uictl.imu_slave_update = true;
}
#endif

#endif //#ifdef BESUI_TWS_EN

#if defined(CUSTOM_BITRATE) && !defined(FREEMAN_ENABLED_STERO)
static void app_ibrt_codec_user_info_sync(uint8_t *p_buff, uint16_t length);
static void app_ibrt_codec_user_info_sync_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length);
#endif

/* NTT A2DP Ready: use native 32-bit IBRT session, not local device ID. */
static volatile bool ntt_a2dp_ready_valid = false;
static volatile uint32_t ntt_a2dp_ready_session = 0;
static volatile bool ntt_a2dp_ready_sent = false;

extern "C" void ntt_a2dp_sync_ready_reset(void)
{
    ntt_a2dp_ready_valid = false;
    ntt_a2dp_ready_sent = false;
    ntt_a2dp_ready_session = 0;
}

extern "C" void ntt_a2dp_sync_ready_send(uint32_t session)
{
    if (!bts_tws_if_is_tws_link_connected() || ntt_a2dp_ready_sent)
        return;
    uint8_t payload[5] = {0xA2,
        (uint8_t)session, (uint8_t)(session >> 8),
        (uint8_t)(session >> 16), (uint8_t)(session >> 24)};
    ntt_a2dp_ready_sent = true;
    tws_ctrl_send_cmd(APP_TWS_CMD_NTT_A2DP_SLAVE_READY, payload, sizeof(payload));
    EARBUDS_TRACE(1, "[NTT_A2DP_SYNC] SLAVE_READY_TX session=%u", (unsigned)session);
}

extern "C" bool ntt_a2dp_sync_peer_ready(uint32_t session)
{
    return ntt_a2dp_ready_valid && ntt_a2dp_ready_session == session;
}

static void ntt_a2dp_ready_send_handler(uint8_t *data, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_NTT_A2DP_SLAVE_READY, data, length);
}

static void ntt_a2dp_ready_receive_handler(uint16_t seq, uint8_t *data, uint16_t length)
{
    (void)seq;
    if (!data || length != 5 || data[0] != 0xA2)
        return;
    const uint32_t session = (uint32_t)data[1] | ((uint32_t)data[2] << 8) |
        ((uint32_t)data[3] << 16) | ((uint32_t)data[4] << 24);
    ntt_a2dp_ready_session = session;
    ntt_a2dp_ready_valid = true;
    EARBUDS_TRACE(1, "[NTT_A2DP_SYNC] MASTER_READY_RX session=%u", (unsigned)session);
}

#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
/* Separate two-byte state: no changes to BATTERY_LEVEL_SYNC or BLE payloads. */
extern "C" bool ntt_low_bat_prompt_tws_send(uint16_t state)
{
    if (!bts_tws_if_is_tws_link_connected())
        return false;
    uint8_t data[2] = {(uint8_t)state, (uint8_t)(state >> 8)};
    return tws_ctrl_send_cmd(APP_TWS_CMD_NTT_LOW_BAT_PROMPT_SYNC, data, sizeof(data)) == 0;
}

static void ntt_low_bat_prompt_send_handler(uint8_t *data, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_NTT_LOW_BAT_PROMPT_SYNC, data, length);
}

static void ntt_low_bat_prompt_receive_handler(uint16_t seq, uint8_t *data, uint16_t length)
{
    (void)seq;
    if (data == NULL || length != 2 || !(data[1] & 0x80) ||
        !bts_tws_if_is_tws_link_connected())
        return;
    const uint16_t state = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
    ntt_low_bat_prompt_peer_rx(state);
}
#endif

static const app_tws_cmd_instance_t g_ibrt_custom_cmd_handler_table[]=
{
    {
        APP_IBRT_CUSTOM_CMD_TEST1,                              "TWS_CMD_TEST1",
        app_ibrt_customif_test1_cmd_send,
        app_ibrt_customif_test1_cmd_send_handler,               0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,           app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_IBRT_CUSTOM_CMD_TEST2,                              "TWS_CMD_TEST2",
        app_ibrt_customif_test2_cmd_send,
        app_ibrt_customif_test2_cmd_send_handler,               RSP_TIMEOUT_DEFAULT,
        app_ibrt_customif_test2_cmd_send_rsp_timeout_handler,   app_ibrt_customif_test2_cmd_send_rsp_handler,
        app_ibrt_customif_test2_cmd_send_tx_done_handler,
        APP_TWS_CMD_PRIO_0
    },
//-------------------------------------------------------------------------------------------------------
#if 1 //def BESUI_TWS_EN
#ifdef BESUI_APP_EN
    {
        APP_TWS_CMD_SEND_TOTA_BATTERY_LEVEL_CMD,            "SYNC_TOTA_BATTERY_LEVEL",
        app_ibrt_sync_tota_battery_level,
        app_ibrt_sync_tota_battery_level_handler,        0,
        app_ibrt_cmd_rsp_timeout_handler_null,          app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_SEND_TOTA_BATTERY_LEVEL_RSP,            "SYNC_TOTA_BATTERY_LEVEL_RSP",
        app_ibrt_sync_tota_battery_level_rsp,
        app_ibrt_sync_tota_battery_level_rsp_handler,        0,
        app_ibrt_cmd_rsp_timeout_handler_null,          app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_CAPSENSOR_WEAR,                         "CAPSENSOR_WEAR_TX",
        app_ibrt_tws_capsensor_wear_tx,
        app_ibrt_tws_capsensor_wear_rx_handler,                              0,
        app_ibrt_cmd_rsp_timeout_handler_null,              app_ibrt_cmd_rsp_handler_null,
    },
#endif
#ifdef ALGO_INFO_SYNC_EN
    {
        APP_TWS_CMD_SYNC_EQ,                                    "APP_TWS_CMD_SYNC_EQ",
        app_ibrt_customif_sync_eq,
        app_ibrt_customif_sync_eq_handler,                      0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_SYNC_BESSPA,                                "APP_TWS_CMD_SYNC_BESSPA",
        app_ibrt_customif_sync_besspa,
        app_ibrt_customif_sync_besspa_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_SYNC_DOLBY,                                "APP_TWS_CMD_SYNC_DOLBY",
        app_ibrt_customif_sync_dolby,
        app_ibrt_customif_sync_dolby_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
#endif
    {
        APP_TWS_CMD_POWEROFF_SHUTDOWN_SYNC,                    "APP_TWS_CMD_POWEROFF_SHUTDOWN_SYNC",
        app_ibrt_customif_sync_poweroff_shutdown_send,
        app_ibrt_customif_sync_poweroff_shutdown_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_BATTERY_LEVEL_SYNC,                    "APP_TWS_CMD_BATTERY_LEVEL_SYNC",
        app_ibrt_customif_sync_battery_level_send,
        app_ibrt_customif_sync_battery_level_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
#ifdef BESUI_GAME_EN
    {
        APP_TWS_CMD_SWITCH_GAME_MODE_SYNC,                    "APP_TWS_CMD_SWITCH_GAME_MODE_SYNC",
        app_ibrt_customif_sync_game_mode_send,
        app_ibrt_customif_sync_game_mode_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
#endif
    {
        APP_TWS_CMD_SWITCH_LED_MODE_SYNC,                    "APP_TWS_CMD_SWITCH_LED_MODE_SYNC",
        app_ibrt_customif_sync_led_mode_send,
        app_ibrt_customif_sync_led_mode_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_BTADDR_SYNC,                    "APP_TWS_CMD_BTADDR_SYNC",
        app_ibrt_customif_sync_btaddr_send,
        app_ibrt_customif_sync_btaddr_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_CLEAR_PIARLIST_SYNC,                    "APP_TWS_CMD_CLEAR_PIARLIST_SYNC",
        app_ibrt_customif_sync_clear_pairlist_send,
        app_ibrt_customif_sync_clear_pairlist_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },

    {
        APP_TWS_CMD_SPACE_AUDIO_SYNC_STATUS,                    "APP_TWS_CMD_SPACE_AUDIO_SYNC_STATUS",
        app_ibrt_customif_sync_space_audio_status_send,
        app_ibrt_customif_sync_space_audio_status_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_SET_OPENRECONNET_STATUS,                    "APP_TWS_CMD_SET_OPENRECONNET_STATUS",
        app_ibrt_customif_sync_set_reconnect_status_send,
        app_ibrt_customif_sync_set_reconnect_status_send_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
    {
        APP_TWS_CMD_SYNC_SOMETHING,                             "APP_TWS_CMD_SYNC_SOMETHING",
        app_ibrt_customif_sync_something,
        app_ibrt_customif_sync_something_handler,               0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
#if defined(OTA_BOOT_SYNC_EN)
    {
        APP_TWS_CMD_SYNC_OTABOOT,                                  "APP_TWS_CMD_SYNC_OTABOOT",
        app_ibrt_customif_sync_otaboot,
        app_ibrt_customif_sync_otaboot_handler,                   0,
        app_ibrt_cmd_rsp_timeout_handler_null,                  app_ibrt_cmd_rsp_handler_null
    },
#endif
#endif //#ifdef BESUI_TWS_EN
	{
        APP_TWS_CMD_SYNC_MUSIC_EQ,                              "TWS_CMD_MUSIC_EQ",
        app_ibrt_customif_music_eq_cmd_send,
        app_ibrt_customif_music_eq_cmd_send_handler,               0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,           app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
#ifdef NTT_LOW_BAT_PROMPT_SYNC_ENABLED
    {
        APP_TWS_CMD_NTT_LOW_BAT_PROMPT_SYNC, "NTT_LOW_BAT_PROMPT_SYNC",
        ntt_low_bat_prompt_send_handler, ntt_low_bat_prompt_receive_handler, 0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,
        app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
#endif
    {
        APP_TWS_CMD_NTT_A2DP_SLAVE_READY, "NTT_A2DP_SLAVE_READY",
        ntt_a2dp_ready_send_handler, ntt_a2dp_ready_receive_handler, 0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,
        app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_TWS_CMD_SYNC_EQ6_MODE,                              "TWS_CMD_SYNC_EQ6_MODE",
        app_ibrt_customif_eq6_mode_cmd_send,
        app_ibrt_customif_eq6_mode_cmd_receive,                  0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,           app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_TWS_CMD_NTT_DELETE_MOBILE_RECORD,                   "NTT_DELETE_MOBILE_RECORD",
        ntt_tws_delete_mobile_record_send,
        ntt_tws_delete_mobile_record_receive,                   0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,           app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_TWS_CMD_SYNC_BUTTON_MAP,                              "TWS_CMD_BUTTON_MAO",
        app_ibrt_customif_button_map_cmd_send,
        app_ibrt_customif_button_map_cmd_send_handler,               0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,           app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_TWS_CMD_SYNC_BT_NAME,                              "TWS_CMD_SYNC_BT_NAME",
        app_ibrt_customif_sync_bt_name_cmd_send,
        app_ibrt_customif_sync_bt_name_cmd_send_handler,               0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,           app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_TWS_CMD_SYNC_COLOR_CODE,                            "SYNC_COLOR_CODE",
        app_ibrt_customif_sync_color_code_send,
        app_ibrt_customif_sync_color_code_received_handler,             0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,           app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_TWS_CMD_SYNC_CASE_STATE,                        "SYNC_CASE_STATE",
        ntt_case_state_sync_send_handler,
        ntt_case_state_sync_receive_handler,                0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,       app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },
    {
        APP_TWS_CMD_KEY_RECONNECT_REQUEST,                  "KEY_RECONNECT_REQUEST",
        ntt_key_reconnect_request_send_handler,
        ntt_key_reconnect_request_receive_handler,              0,
        app_ibrt_custom_cmd_rsp_timeout_handler_null,       app_ibrt_custom_cmd_rsp_handler_null,
        app_ibrt_custom_cmd_tx_done_handler_null,
        APP_TWS_CMD_PRIO_0
    },

    {
        APP_TWS_CMD_GET_PEER_FW_VERSION,                    "GET_PEER_FW_VERSION",
        app_ibrt_customif_get_peer_fw_version_cmd_send,
        app_ibrt_customif_get_peer_fw_version_cmd_handler,      RSP_TIMEOUT_DEFAULT,
        app_ibrt_customif_get_peer_fw_version_rsp_timeout_handler, app_ibrt_customif_get_peer_fw_version_rsp_handler,
        app_ibrt_customif_get_peer_fw_version_tx_done_handler,
        APP_TWS_CMD_PRIO_0
    },
};

static app_tws_cmd_timer_instance_t *g_ibrt_custom_cmd_handler_var_table[ARRAY_SIZE(g_ibrt_custom_cmd_handler_table)];
/****************************function defination****************************/
int app_ibrt_customif_cmd_table_get(void **cmd_tbl, void ***cmd_var_tbl, uint16_t *cmd_size)
{
    *cmd_tbl = (void *)&g_ibrt_custom_cmd_handler_table;
    *cmd_size = ARRAY_SIZE(g_ibrt_custom_cmd_handler_table);
    *cmd_var_tbl = (void **)&g_ibrt_custom_cmd_handler_var_table;
    return 0;
}

void app_ibrt_customif_cmd_test(ibrt_custom_cmd_test_t *cmd_test)
{
    tws_ctrl_send_cmd(APP_IBRT_CUSTOM_CMD_TEST1, (uint8_t*)cmd_test, sizeof(ibrt_custom_cmd_test_t));
    tws_ctrl_send_cmd(APP_IBRT_CUSTOM_CMD_TEST2, (uint8_t*)cmd_test, sizeof(ibrt_custom_cmd_test_t));
}

static void app_ibrt_customif_test1_cmd_send(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_IBRT_CUSTOM_CMD_TEST1, p_buff, length);
    EARBUDS_TRACE(1, "%s", __func__);
}

static void app_ibrt_customif_test1_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(1, "%s", __func__);
}

static void app_ibrt_customif_test2_cmd_send(uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(1, "%s", __func__);
    app_ibrt_send_cmd_with_rsp(APP_IBRT_CUSTOM_CMD_TEST2, p_buff, length);
}

static void app_ibrt_customif_test2_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(1, "%s", __func__);
    tws_ctrl_send_rsp(APP_IBRT_CUSTOM_CMD_TEST2, rsp_seq, p_buff, length);
}

static void app_ibrt_customif_test2_cmd_send_rsp_timeout_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(1, "%s", __func__);
}

static void app_ibrt_customif_test2_cmd_send_rsp_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(1, "%s", __func__);
}

static void app_ibrt_customif_test2_cmd_send_tx_done_handler(uint16_t cmdcode, uint16_t rsp_seq, uint8_t *ptrParam, uint16_t paramLen)
{
    EARBUDS_TRACE(1, "%s", __func__);

    EARBUDS_TRACE(0,
        "[NTT_TWS] role=%s ui_slave=%d tws_connected=%d mobile_connected=%d",
        app_ibrt_middleware_is_ui_slave() ? "SLAVE" : "MASTER",
        app_ibrt_middleware_is_ui_slave(),
        bts_tws_if_is_tws_link_connected(),
        app_bt_ibrt_has_mobile_link_connected());

        if (out_of_case_reconnect)
        {
            ntt_tws_reconnect_after_mobile_profiles_ready_check();
        }

}

static void app_ibrt_customif_music_eq_cmd_send(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_MUSIC_EQ, p_buff, length);
    EARBUDS_TRACE(1, "%s", __func__);
}

static void app_ibrt_customif_music_eq_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(1, "%s", __func__);
    if (!p_buff || length < 1)
        return;
    const bool key_cmd = (length >= 6 && p_buff[5] == 0xA6);
    if (key_cmd)
    {
        const uint32_t tick = ntt_eq_tws_read_tick(&p_buff[1]);
        ntt_eq_prompt_preduck_schedule(tick);
        if (p_buff[0] <= 6 && ntt_eq_key_schedule_apply(p_buff[0], tick))
        {
            struct nvrecord_env_t *env = NULL;
            nv_record_env_get(&env);
            if (env && env->eq_index_data != p_buff[0])
            {
                env->eq_index_data = p_buff[0];
                nv_record_env_set(env);
            }
            EARBUDS_TRACE(2, "[NTT_EQ_FIX6] PEER_KEY_EQ preset=%u tick=%u",
                          (unsigned)p_buff[0], (unsigned)tick);
            return;
        }
    }
    else
        EARBUDS_TRACE(0, "[NTT_EQ_FIX10] APP_EQ_RX index=%u no_fade", (unsigned)p_buff[0]);
    ntt_eq_key_cancel_pending();
    struct nvrecord_env_t *nvrecord_env;
	nv_record_env_get(&nvrecord_env);
	uint8_t eq_index = p_buff[0];
	if((eq_index >=0) && (eq_index <= 6))
	{
        if (eq_index != nvrecord_env->eq_index_data)
        {
            nvrecord_env->eq_index_data = eq_index;
            nv_record_env_set(nvrecord_env);
        }

			audio_eq_set_cfg(NULL, audio_eq_cfg_vol_list[eq_index], AUDIO_EQ_TYPE_HW_DAC_IIR);
            ntt_audio_drc_apply_by_eq_index(eq_index);
			
			EARBUDS_TRACE(1, "success_set_eq %s", __func__);

		EARBUDS_TRACE(1, "%s,eq_index:%d", __func__,eq_index);
	}
			
}

extern "C" void ntt_eq6_sync_from_peer(uint8_t enable,uint8_t original_eq_index);

static void app_ibrt_customif_eq6_mode_cmd_send(uint8_t *p_buff,uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_EQ6_MODE,p_buff,length);
}

static void app_ibrt_customif_eq6_mode_cmd_receive(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length)
{
    if ((p_buff == NULL) || (length < 2))
    {
        EARBUDS_TRACE(0,"[EQ6][TWS][RX] invalid length=%u",(unsigned)length);
        return;
    }

    uint8_t enable = p_buff[0];
    uint8_t original_eq = p_buff[1];

    if ((enable > 1) || (original_eq > 4))
    {
        EARBUDS_TRACE(0,"[EQ6][TWS][RX] invalid enable=%u original=%u",(unsigned)enable,(unsigned)original_eq);
        return;
    }

    if (length >= 7 && p_buff[6] == 0xA6)
    {
        const uint32_t tick = ntt_eq_tws_read_tick(&p_buff[2]);
        ntt_eq_prompt_preduck_schedule(tick);
        ntt_eq6_sync_from_peer_key(enable, original_eq, tick);
        return;
    }
    EARBUDS_TRACE(0, "[NTT_EQ_FIX10] APP_EQ6_RX enable=%u no_fade", (unsigned)enable);
    ntt_eq_key_cancel_pending();
    ntt_eq6_sync_from_peer(enable,original_eq);
}

static void app_ibrt_customif_button_map_cmd_send(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_BUTTON_MAP, p_buff, length);
    EARBUDS_TRACE(1, "%s", __func__);
}

static keymap_load_config_cb keymap_load_config_callback = NULL;
void app_ibrt_customifsetbuttonmap_cb(keymap_load_config_cb callback)
{
    keymap_load_config_callback = callback;
}

static void app_ibrt_customif_button_map_cmd_send_handler(uint16_t rsp_seq, uint8_t *p_buff, uint16_t length)
{
    EARBUDS_TRACE(1, "%s,length:%d", __func__,length);
	uint8_t button_number = p_buff[0];
	struct nvrecord_env_t *nvrecord_env;
    nv_record_env_get(&nvrecord_env);
	
	nvrecord_env->key_map_number = button_number;
	
	for(int i = 0;i<button_number;i++)
	{
		nvrecord_env->key_map_action[i] = p_buff[i*2+1];
		nvrecord_env->key_map_func[i] = p_buff[i*2+2];
	}

	nv_record_env_set(nvrecord_env);

	if(keymap_load_config_callback)
		keymap_load_config_callback();

#if 0	
	for(int i=0;i<button_number;i++){
		//printf("%02x,",p_buff[i]);
		EARBUDS_TRACE(1, "%02x,%02x,",nvrecord_env->key_map_action[i], nvrecord_env->key_map_func[i]);
	}
	EARBUDS_TRACE(1, "END%s", __func__);
#endif			
}

static void app_ibrt_customif_sync_bt_name_cmd_send(uint8_t *p_buff, uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_BT_NAME, p_buff, length);
    EARBUDS_TRACE(1, "%s", __func__);
}

#define NTT_BT_NAME_MAX_LEN                 50
#define NTT_BT_NAME_DELAY_WRITE_MS          10000

static char ntt_pending_sync_bt_name[NTT_BT_NAME_MAX_LEN + 1] = {0};
static uint16_t ntt_pending_sync_bt_name_len = 0;
static bool ntt_pending_sync_bt_name_valid = false;
static osTimerId ntt_sync_bt_name_write_timer = NULL;

static void ntt_sync_bt_name_write_timer_handler(void const *param);

osTimerDef(NTT_SYNC_BT_NAME_WRITE_TIMER,
           ntt_sync_bt_name_write_timer_handler);

static bool ntt_is_a2dp_streaming_now(void)
{
#ifdef MEDIA_PLAYER_SUPPORT
    if (app_bt_stream_isrun(APP_BT_STREAM_A2DP_SBC) || app_bt_stream_isrun(APP_BT_STREAM_A2DP_AAC))
    {
        return true;
    }
#endif

    return false;
}

static void ntt_sync_bt_name_delay_write_start(void)
{
    if (ntt_sync_bt_name_write_timer == NULL)
    {
        ntt_sync_bt_name_write_timer =
            osTimerCreate(osTimer(NTT_SYNC_BT_NAME_WRITE_TIMER),
                          osTimerOnce,
                          NULL);
    }

    if (ntt_sync_bt_name_write_timer)
    {
        osTimerStop(ntt_sync_bt_name_write_timer);
        osTimerStart(ntt_sync_bt_name_write_timer,
                     NTT_BT_NAME_DELAY_WRITE_MS);
    }
}

static void ntt_sync_bt_name_write_timer_handler(void const *param)
{
    if (!ntt_pending_sync_bt_name_valid)
    {
        return;
    }

    if (ntt_is_a2dp_streaming_now())
    {
        EARBUDS_TRACE(0,
            "[BT_NAME_SYNC] A2DP streaming, delay factory write again");

        ntt_sync_bt_name_delay_write_start();
        return;
    }

    EARBUDS_TRACE(2,
        "[BT_NAME_SYNC] factory write name=%s len=%d",
        ntt_pending_sync_bt_name,
        ntt_pending_sync_bt_name_len);

    if (factory_section_set_bt_name(ntt_pending_sync_bt_name,
                                    ntt_pending_sync_bt_name_len))
    {
        EARBUDS_TRACE(0,
            "[BT_NAME_SYNC] factory_section_set_bt_name failed");

        ntt_sync_bt_name_delay_write_start();
        return;
    }

    ntt_pending_sync_bt_name_valid = false;

    EARBUDS_TRACE(0,
        "[BT_NAME_SYNC] factory write done");
}

static void app_ibrt_customif_sync_bt_name_cmd_send_handler(uint16_t rsp_seq,
                                                            uint8_t *p_buff,
                                                            uint16_t length)
{
    EARBUDS_TRACE(1, "%s,length:%d", __func__, length);

    char nameBuffer[NTT_BT_NAME_MAX_LEN + 1] = {0};
    uint16_t name_len = 0;

    if (p_buff == NULL || length == 0)
    {
        EARBUDS_TRACE(0, "[BT_NAME_SYNC] invalid name data");
        return;
    }

    name_len = (length > NTT_BT_NAME_MAX_LEN) ?
               NTT_BT_NAME_MAX_LEN : length;

    memcpy(nameBuffer, p_buff, name_len);
    nameBuffer[name_len] = '\0';

    const char *old_name = (const char *)factory_section_get_bt_name();

    if (old_name && strcmp(old_name, nameBuffer) == 0)
    {
        EARBUDS_TRACE(1,
            "[BT_NAME_SYNC] same name, skip factory write: %s",
            nameBuffer);
        return;
    }

    EARBUDS_TRACE(2,
        "[BT_NAME_SYNC] pending update name: old=%s new=%s",
        old_name ? old_name : "NULL",
        nameBuffer);

    memset(ntt_pending_sync_bt_name, 0, sizeof(ntt_pending_sync_bt_name));
    memcpy(ntt_pending_sync_bt_name, nameBuffer, name_len + 1);

    ntt_pending_sync_bt_name_len = name_len + 1;
    ntt_pending_sync_bt_name_valid = true;

    ntt_sync_bt_name_delay_write_start();
}

void app_ibrt_customif_cmd_sync_bt_name(uint8_t *p_buff, uint16_t length)
{
	if (!bts_tws_if_is_tws_link_connected())
    {
        return;
    }

	uint8_t cmd_sync_bt_name[50] = {0};
	memcpy(cmd_sync_bt_name,p_buff,length);
	
	EARBUDS_TRACE(0, "[UITWS]%s index %d ",__func__, length);
	tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_BT_NAME, cmd_sync_bt_name, length);
}

#define NTT_CASE_SYNC_VERSION       2
#define NTT_CASE_SYNC_MAGIC         0xCA

typedef struct __attribute__((packed))
{
    uint8_t magic;
    uint8_t version;
    uint8_t case_state;
    uint8_t sequence;
    uint8_t auto_pairing;
} NTT_CASE_SYNC_PACKET_T;

extern "C" void ntt_key_role_switch_block_cancel(void);
extern "C" void ntt_pairing_case_stop(void);
static volatile NTT_CASE_STATE_E g_ntt_local_case_state = NTT_CASE_STATE_UNKNOWN;
static volatile NTT_CASE_STATE_E g_ntt_peer_case_state = NTT_CASE_STATE_UNKNOWN;
static uint8_t g_ntt_case_state_sequence = 0;
extern "C" void ntt_pair_led_auto_report_fix9(void);
static bool g_ntt_auto_pairing_led_local = false;
static bool g_ntt_auto_pairing_led_peer = false;
static bool ntt_case_state_send_to_peer(NTT_CASE_STATE_E state);

extern "C" bool ntt_auto_pairing_led_active(void)
{
    return bts_tws_if_is_tws_link_connected() &&
           g_ntt_local_case_state == NTT_CASE_STATE_IN_CASE &&
           g_ntt_peer_case_state == NTT_CASE_STATE_IN_CASE &&
           (g_ntt_auto_pairing_led_local || g_ntt_auto_pairing_led_peer);
}

extern "C" void ntt_auto_pairing_led_set(bool enabled)
{
    g_ntt_auto_pairing_led_local = enabled;
    EARBUDS_TRACE(1, "[NTT_PAIR_CASE][FIX8] local auto pairing LED=%d", enabled);
    if (ntt_case_state_is_valid((uint8_t)g_ntt_local_case_state))
        ntt_case_state_send_to_peer(g_ntt_local_case_state);
}


/*
 * Optional callback。
 *
 * 可在 app_ibrt_customif_ui.cpp 提供強實作，
 * 當本機 case state 改變時執行 reconnect、role switch 等流程。
 */
/*
 * Optional callback.
 *
 * app_ibrt_customif_ui.cpp 可以提供同名 strong function。
 */
extern "C" void ntt_case_state_local_changed_callback(
    NTT_CASE_STATE_E state) __attribute__((weak));

extern "C" void ntt_case_state_peer_changed_callback(
    NTT_CASE_STATE_E state) __attribute__((weak));


extern "C" void ntt_case_state_local_changed_callback(
    NTT_CASE_STATE_E state)
{
    EARBUDS_TRACE(1,"[NTT_CASE_SYNC][WEAK_LOCAL_CB] state=%d",state);
}


extern "C" void ntt_case_state_peer_changed_callback(
    NTT_CASE_STATE_E state)
{
    EARBUDS_TRACE(1,"[NTT_CASE_SYNC][WEAK_PEER_CB] state=%d",state);
}

/*
 * Optional callback。
 *
 * Peer 狀態更新時呼叫。
 */

static const char *ntt_case_state_to_string(NTT_CASE_STATE_E state)
{
    switch (state)
    {
        case NTT_CASE_STATE_IN_CASE:
            return "IN_CASE";

        case NTT_CASE_STATE_OUT_CASE:
            return "OUT_CASE";

        default:
            return "UNKNOWN";
    }
}


bool ntt_case_state_is_valid(uint8_t state)
{
    return state == NTT_CASE_STATE_IN_CASE || state == NTT_CASE_STATE_OUT_CASE;
}


/*
 * 真正透過 IBRT link 傳送封包。
 */
static bool ntt_case_state_send_to_peer(NTT_CASE_STATE_E state)
{
    NTT_CASE_SYNC_PACKET_T packet;

    if (!ntt_case_state_is_valid((uint8_t)state))
    {
        EARBUDS_TRACE(1,"[NTT_CASE_SYNC] invalid send state=%d",state);
        return false;
    }

    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(2,"[NTT_CASE_SYNC] TWS disconnected, save only state=%s(%d)",ntt_case_state_to_string(state),state);
        return false;
    }

    packet.magic = NTT_CASE_SYNC_MAGIC;
    packet.version = NTT_CASE_SYNC_VERSION;
    packet.case_state = (uint8_t)state;
    packet.sequence = ++g_ntt_case_state_sequence;
    packet.auto_pairing = (g_ntt_auto_pairing_led_local && state == NTT_CASE_STATE_IN_CASE) ? 1 : 0;

    EARBUDS_TRACE(3,"[NTT_CASE_SYNC][TX] state=%s(%d) seq=%u",ntt_case_state_to_string(state),state,packet.sequence);
    tws_ctrl_send_cmd(APP_TWS_CMD_SYNC_CASE_STATE,(uint8_t *)&packet,sizeof(packet));
    return true;
}


/*
 * Battery debounce 完成後的主要入口。
 */
extern "C"
void ntt_case_state_sync_local_update(bool in_case)
{
    NTT_CASE_STATE_E new_state =
        in_case ?
        NTT_CASE_STATE_IN_CASE :
        NTT_CASE_STATE_OUT_CASE;

    NTT_CASE_STATE_E old_state =
        g_ntt_local_case_state;

    /*
     * 狀態相同時，不能一律直接 return。
     *
     * 特別是：
     * local state 可能在 UART idle timeout 前，
     * 已經被其他流程設定為 OUT_CASE。
     *
     * 此時 UART idle timeout 才是真正確認離盒的事件，
     * 必須再次觸發 local callback，讓 Master Recovery
     * 有機會執行手機回連。
     */
    if (old_state == new_state)
    {
        EARBUDS_TRACE(
            3,
            "[NTT_CASE_SYNC] duplicate local "
            "state=%s(%d)",
            ntt_case_state_to_string(new_state),
            new_state);

        /*
         * 重複 OUT_CASE：
         *
         * 再執行一次 callback。
         * callback 內已有 owner、role、mobile link、
         * reconnect_started 等防重複條件。
         */
        if (new_state == NTT_CASE_STATE_OUT_CASE)
        {
            EARBUDS_TRACE(
                0,
                "[NTT_CASE_SYNC] duplicate OUT "
                "-> run local recovery callback");

            EARBUDS_TRACE(0,
                "[NTT_PAIR_CASE][FIX4] duplicate LOCAL OUT -> stop pairing");
            ntt_pairing_case_stop();
            ntt_case_state_local_changed_callback(
                new_state);

            /*
             * 同時重新同步給 Peer。
             *
             * 避免本機已經是 OUT，但 Peer 尚未收到
             * custom case-state packet。
             */
            ntt_case_state_send_to_peer(
                new_state);
        }
        else
        {
            /*
             * 重複 IN_CASE 不需要重跑 callback，
             * 避免反覆執行入盒 reset 或 Pause 檢查。
             */
            EARBUDS_TRACE(
                0,
                "[NTT_CASE_SYNC] duplicate IN ignored");
        }

        return;
    }

    g_ntt_local_case_state = new_state;
    if (new_state != NTT_CASE_STATE_OUT_CASE)
        ntt_hfp_battery_role_set_armed(false);
    /* Logical OUT_CASE also supports reconnect and RSSI inference.
     * It must not enable the APP discharge-only filter by itself. */
    if (new_state == NTT_CASE_STATE_OUT_CASE)
        g_ntt_auto_pairing_led_local = false;
    /*
     * Test19 Fix4: enforce pairing shutdown at the case-state source,
     * before reconnect/role-switch callbacks and peer notification.
     * Do not wait for the 20+ second role switch to clear inquiry scan.
     */
    if (new_state == NTT_CASE_STATE_OUT_CASE)
    {
        EARBUDS_TRACE(0,
            "[NTT_PAIR_CASE][FIX4] LOCAL OUT source -> stop pairing now");
        ntt_pairing_case_stop();
    }
    if (new_state == NTT_CASE_STATE_IN_CASE)
        ntt_key_role_switch_block_cancel();

    EARBUDS_TRACE(
        3,
        "[NTT_CASE_SYNC] local changed "
        "%s(%d) -> %s(%d)",
        ntt_case_state_to_string(old_state),
        old_state,
        ntt_case_state_to_string(new_state),
        new_state);

    /*
     * 先執行本機流程。
     */
    ntt_case_state_local_changed_callback(
        new_state);

    /*
     * 再同步給另一耳。
     */
    ntt_case_state_send_to_peer(
        new_state);
}


/*
 * TWS 連線建立後重新同步一次。
 */
extern "C"
void ntt_case_state_sync_resend(void)
{
    /* TWS link restoration is the earliest reliable opportunity to
     * forward a Missing Key event recorded while the peer was offline. */
    ntt_tws_auth_diag_link_check();
    NTT_CASE_STATE_E state = g_ntt_local_case_state;

    EARBUDS_TRACE(
        3,
        "[NTT_CASE_SYNC] resend local=%s(%d) tws=%d",
        ntt_case_state_to_string(state),
        state,
        bts_tws_if_is_tws_link_connected());

    if (state == NTT_CASE_STATE_UNKNOWN)
    {
        EARBUDS_TRACE(0,"[NTT_CASE_SYNC] resend ignored: local unknown");
        return;
    }

    ntt_case_state_send_to_peer(state);
}


/*
 * Custom command 發送 handler。
 *
 * tws_ctrl_send_cmd() 最後會進到這裡。
 */
static void ntt_case_state_sync_send_handler(uint8_t *p_buff,uint16_t length)
{
    if (p_buff == NULL || length != sizeof(NTT_CASE_SYNC_PACKET_T))
    {
        EARBUDS_TRACE(2,"[NTT_CASE_SYNC][SEND] invalid buffer=%p length=%u",p_buff,length);
        return;
    }

    app_ibrt_send_cmd_without_rsp(APP_TWS_CMD_SYNC_CASE_STATE,p_buff,length);
}


/*
 * Peer 收到命令後的 handler。
 */
static void ntt_case_state_sync_receive_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length)
{
    NTT_CASE_SYNC_PACKET_T packet;
    NTT_CASE_STATE_E new_peer_state;
    NTT_CASE_STATE_E old_peer_state;

    (void)rsp_seq;

    if (p_buff == NULL || length != sizeof(NTT_CASE_SYNC_PACKET_T))
    {
        EARBUDS_TRACE(2,"[NTT_CASE_SYNC][RX] invalid buffer=%p length=%u",p_buff,length);
        return;
    }

    memcpy(&packet,p_buff,sizeof(packet));

    if (packet.magic != NTT_CASE_SYNC_MAGIC)
    {
        EARBUDS_TRACE(1,"[NTT_CASE_SYNC][RX] invalid magic=0x%02X",packet.magic);
        return;
    }

    if (packet.version != NTT_CASE_SYNC_VERSION)
    {
        EARBUDS_TRACE(
            2,
            "[NTT_CASE_SYNC][RX] unsupported version=%u expected=%u",
            packet.version,
            NTT_CASE_SYNC_VERSION);

        return;
    }

    if (!ntt_case_state_is_valid(packet.case_state))
    {
        EARBUDS_TRACE(1,"[NTT_CASE_SYNC][RX] invalid state=%u",packet.case_state);
        return;
    }

    new_peer_state = (NTT_CASE_STATE_E)packet.case_state;
    g_ntt_auto_pairing_led_peer = (packet.auto_pairing != 0 && new_peer_state == NTT_CASE_STATE_IN_CASE);
    EARBUDS_TRACE(1, "[NTT_PAIR_CASE][FIX8] peer auto pairing LED=%d", g_ntt_auto_pairing_led_peer);
    old_peer_state = g_ntt_peer_case_state;
    EARBUDS_TRACE(
        4,
        "[NTT_CASE_SYNC][RX] peer state=%s(%d) seq=%u old=%s(%d)",
        ntt_case_state_to_string(new_peer_state),
        new_peer_state,
        packet.sequence,
        ntt_case_state_to_string(old_peer_state),
        old_peer_state);

    if (old_peer_state == new_peer_state)
    {
        EARBUDS_TRACE(1,"[NTT_CASE_SYNC][RX] duplicate peer ignored");
        return;
    }

    g_ntt_peer_case_state = new_peer_state;
    if (new_peer_state != NTT_CASE_STATE_OUT_CASE)
        ntt_hfp_battery_role_set_armed(false);
    if (g_ntt_auto_pairing_led_peer)
    {
        ntt_pair_led_auto_report_fix9();
    }
    if (new_peer_state == NTT_CASE_STATE_IN_CASE)
        ntt_key_role_switch_block_cancel();
    ntt_case_state_peer_changed_callback(new_peer_state);
    EARBUDS_TRACE(
        4,
        "[NTT_CASE_SYNC] result local=%s(%d) peer=%s(%d)",
        ntt_case_state_to_string(g_ntt_local_case_state),
        g_ntt_local_case_state,
        ntt_case_state_to_string(g_ntt_peer_case_state),
        g_ntt_peer_case_state);
}


extern "C"
NTT_CASE_STATE_E ntt_case_state_get_local(void)
{
    return g_ntt_local_case_state;
}


extern "C"
NTT_CASE_STATE_E ntt_case_state_get_peer(void)
{
    return g_ntt_peer_case_state;
}


extern "C"
bool ntt_case_state_is_local_out(void)
{
    return g_ntt_local_case_state == NTT_CASE_STATE_OUT_CASE;
}


extern "C"
bool ntt_case_state_is_peer_out(void)
{
    return g_ntt_peer_case_state == NTT_CASE_STATE_OUT_CASE;
}


extern "C"
bool ntt_case_state_are_both_out(void)
{
    return g_ntt_local_case_state == NTT_CASE_STATE_OUT_CASE && g_ntt_peer_case_state == NTT_CASE_STATE_OUT_CASE;
}

#define NTT_KEY_RECONNECT_LOCK_MS 3000

static bool g_ntt_key_reconnect_running = false;

static void ntt_key_reconnect_unlock_handler(
    void const *param);

osTimerDef(
    NTT_KEY_RECONNECT_UNLOCK_TIMER,
    ntt_key_reconnect_unlock_handler);

static osTimerId g_ntt_key_reconnect_unlock_timer = NULL;

static void ntt_key_reconnect_unlock_handler(
    void const *param)
{
    (void)param;

    g_ntt_key_reconnect_running = false;

    EARBUDS_TRACE(
        0,
        "[NTT_KEY_RECONNECT] unlock");
}

static void ntt_key_reconnect_lock_start(void)
{
    if (g_ntt_key_reconnect_unlock_timer == NULL)
    {
        g_ntt_key_reconnect_unlock_timer =
            osTimerCreate(
                osTimer(
                    NTT_KEY_RECONNECT_UNLOCK_TIMER),
                osTimerOnce,
                NULL);
    }

    if (g_ntt_key_reconnect_unlock_timer != NULL)
    {
        osTimerStop(
            g_ntt_key_reconnect_unlock_timer);

        osTimerStart(
            g_ntt_key_reconnect_unlock_timer,
            NTT_KEY_RECONNECT_LOCK_MS);
    }
}

static void ntt_key_master_start_reconnect(void)
{
    uint8_t role =
        app_ibrt_if_get_ui_role();

    uint8_t conn_devices =
        app_bt_count_connected_device();

    EARBUDS_TRACE(
        3,
        "[NTT_KEY_RECONNECT] execute role=%d conn=%d running=%d",
        role,
        conn_devices,
        g_ntt_key_reconnect_running);

    if (role != TWS_UI_MASTER && role != TWS_UI_UNKNOWN)
    {
        EARBUDS_TRACE(2,"[NTT_KEY_RECONNECT] reject role=%d",role);

        return;
    }

    if (conn_devices != 0)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_KEY_RECONNECT] reject: mobile connected");

        return;
    }

    if (g_ntt_key_reconnect_running)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_KEY_RECONNECT] duplicate ignored");

        return;
    }

    g_ntt_key_reconnect_running = true;

    ntt_key_reconnect_lock_start();

    EARBUDS_TRACE(
        0,
        "[[NTT_KEY_RECONNECT] LOCAL opening reconnect");

    app_bt_profile_connect_manager_opening_reconnect();
}

static void ntt_key_reconnect_request_send_handler(
    uint8_t *p_buff,
    uint16_t length)
{
    app_ibrt_send_cmd_without_rsp(
        APP_TWS_CMD_KEY_RECONNECT_REQUEST,
        p_buff,
        length);
}

static void ntt_key_reconnect_request_receive_handler(
    uint16_t rsp_seq,
    uint8_t *p_buff,
    uint16_t length)
{
    (void)rsp_seq;
    (void)p_buff;
    (void)length;

    EARBUDS_TRACE(
        2,
        "[NTT_KEY_RECONNECT][RX] role=%d",
        app_ibrt_if_get_ui_role());

    /*
     * 只有 Master 處理 Slave 的回連要求。
     */
    if (app_ibrt_if_get_ui_role() != TWS_UI_MASTER)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_KEY_RECONNECT][RX] ignore: not MASTER");

        return;
    }

    ntt_key_master_start_reconnect();
}

extern "C"
void ntt_key_request_mobile_reconnect(void)
{
    uint8_t role =
        app_ibrt_if_get_ui_role();

    uint8_t conn_devices =
        app_bt_count_connected_device();

    EARBUDS_TRACE(
        3,
        "[NTT_KEY_RECONNECT] request role=%d conn=%d tws=%d",
        role,
        conn_devices,
        bts_tws_if_is_tws_link_connected());

    if (conn_devices != 0)
    {
        EARBUDS_TRACE(
            0,
            "[NTT_KEY_RECONNECT] mobile already connected");

        return;
    }

    /*
     * Master 本機按鍵，直接執行。
     */
    if (role == TWS_UI_MASTER)
    {
        ntt_key_master_start_reconnect();
        return;
    }

    /*
     * Slave 按鍵，通知 Master。
     */
    if (bts_tws_if_is_tws_link_connected())
    {
        uint8_t request = 1;

        EARBUDS_TRACE(
            0,
            "[NTT_KEY_RECONNECT] SLAVE send request to MASTER");

        tws_ctrl_send_cmd(
            APP_TWS_CMD_KEY_RECONNECT_REQUEST,
            &request,
            sizeof(request));

        return;
    }

    /*
     * Slave 且沒有 TWS：
     * 目前不允許直接連手機，避免雙耳競爭。
     */

    if (role == TWS_UI_UNKNOWN)
    {
        /*
        * NTT: Single-ear reconnect
        *
        * TWS disconnected:
        * Allow standalone earbud to reconnect mobile.
        */
        EARBUDS_TRACE(1,"[NTT_KEY_RECONNECT] SINGLE EAR reconnect role=%d",role);
        ntt_key_master_start_reconnect();
    }
}

static void app_ibrt_customif_get_peer_fw_version_cmd_send(uint8_t *p_buff,uint16_t length)
{
    EARBUDS_TRACE(1,
                  "[FW_SYNC][SEND] request peer version len=%u",
                  length);

    app_ibrt_send_cmd_with_rsp(
        APP_TWS_CMD_GET_PEER_FW_VERSION,
        p_buff,
        length);
}

/* Peer 收到 request 後，回傳自己的本機版本：  */
static void app_ibrt_customif_get_peer_fw_version_cmd_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length)
{
    (void)p_buff;

    EARBUDS_TRACE(2,
                  "[FW_SYNC][RX_REQ] seq=%u len=%u",
                  rsp_seq,
                  length);

    EARBUDS_TRACE(3,
                  "[FW_SYNC][RX_REQ] local version=%02X.%02X.%02X",
                  g_ntt_local_fw_version[0],
                  g_ntt_local_fw_version[1],
                  g_ntt_local_fw_version[2]);

    tws_ctrl_send_rsp(
        APP_TWS_CMD_GET_PEER_FW_VERSION,
        rsp_seq,
        (uint8_t *)g_ntt_local_fw_version,
        sizeof(g_ntt_local_fw_version));
}

static void app_ibrt_customif_get_peer_fw_version_rsp_timeout_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length)
{
    (void)p_buff;
    (void)length;

    g_ntt_peer_fw_version_valid = false;

    memset(g_ntt_peer_fw_version,
           0xFF,
           sizeof(g_ntt_peer_fw_version));

    EARBUDS_TRACE(1,
                  "[FW_SYNC][TIMEOUT] seq=%u",
                  rsp_seq);
}

static void app_ibrt_customif_get_peer_fw_version_rsp_handler(uint16_t rsp_seq,uint8_t *p_buff,uint16_t length)
{
    if ((p_buff == NULL) ||
        (length != NTT_EARBUD_FW_VERSION_LEN))
    {
        EARBUDS_TRACE(0,
                "[FW][TWS][RSP] invalid data len=%u",
                (unsigned)length);

        g_ntt_peer_fw_version_valid = false;

        memset(g_ntt_peer_fw_version,
               0xFF,
               sizeof(g_ntt_peer_fw_version));

        return;
    }

    memcpy(g_ntt_peer_fw_version,
           p_buff,
           sizeof(g_ntt_peer_fw_version));

    g_ntt_peer_fw_version_valid = true;

    EARBUDS_TRACE(0,
                "[FW][TWS][RSP] peer version=%u.%u.%u",
                g_ntt_peer_fw_version[0],
                g_ntt_peer_fw_version[1],
                g_ntt_peer_fw_version[2]);

    /*
     * Complete the pending BLE firmware version request after the peer
     * version cache has been updated.
     */
    ntt_fw_version_peer_ready_notify();
}

static void app_ibrt_customif_get_peer_fw_version_tx_done_handler(uint16_t cmdcode,uint16_t rsp_seq,uint8_t *ptrParam,uint16_t paramLen)
{
    (void)ptrParam;

    EARBUDS_TRACE(4,
                  "[FW_SYNC][TX_DONE] cmd=0x%04X seq=%u len=%u tws=%d",
                  cmdcode,
                  rsp_seq,
                  paramLen,
                  bts_tws_if_is_tws_link_connected());
}

void app_ibrt_customif_request_peer_fw_version(void)
{
    uint8_t request = 0x00;

    if (!bts_tws_if_is_tws_link_connected())
    {
        app_ibrt_customif_clear_peer_fw_version();

        EARBUDS_TRACE(0,
                      "[FW_SYNC] request skipped: TWS disconnected");
        return;
    }

    /*
     * 新的一次要求開始前先將 valid 清除。
     * 但保留原始資料也可以；此處清成 FF 比較不會回傳舊版本。
     */
    g_ntt_peer_fw_version_valid = false;

    memset(g_ntt_peer_fw_version,
           0xFF,
           sizeof(g_ntt_peer_fw_version));

    EARBUDS_TRACE(0,
                  "[FW_SYNC] request peer version");

    tws_ctrl_send_cmd(
        APP_TWS_CMD_GET_PEER_FW_VERSION,
        &request,
        sizeof(request));
}

bool app_ibrt_customif_get_peer_fw_version(
    uint8_t version[NTT_EARBUD_FW_VERSION_LEN])
{
    if (version == NULL)
    {
        return false;
    }

    memset(version,
           0xFF,
           NTT_EARBUD_FW_VERSION_LEN);

    if (!bts_tws_if_is_tws_link_connected())
    {
        return false;
    }

    if (!g_ntt_peer_fw_version_valid)
    {
        return false;
    }

    memcpy(version,
           g_ntt_peer_fw_version,
           NTT_EARBUD_FW_VERSION_LEN);

    return true;
}

/*TWS 斷線事件需要呼叫*/
void app_ibrt_customif_clear_peer_fw_version(void)
{
    g_ntt_peer_fw_version_valid = false;

    memset(g_ntt_peer_fw_version,
           0xFF,
           sizeof(g_ntt_peer_fw_version));

    EARBUDS_TRACE(0,
                  "[FW_SYNC] peer version cleared");
}

#endif /* IBRT */

/*
 * Fix5: forward confirmed Missing Key deletion to the other ear.
 * Keep the last pending address in RAM until a TWS link is available.
 * This is best-effort (no response/ACK); power loss before reconnect
 * can discard the pending notification.
 */
static bool s_ntt_missing_key_pending = false;
static uint8_t s_ntt_missing_key_addr[6] = {0};
static uint32_t s_ntt_missing_key_events = 0;

extern "C" void ntt_tws_auth_diag_link_check(void)
{
    if (!s_ntt_missing_key_pending)
        return;

    if (!bts_tws_if_is_tws_link_connected())
    {
        EARBUDS_TRACE(0,
            "[NTT_KEY_MISSING][FIX5] TWS offline; peer delete deferred");
        return;
    }

    EARBUDS_TRACE(1,
        "[NTT_KEY_MISSING][FIX5] send peer mobile delete events=%u",
        (unsigned)s_ntt_missing_key_events);
    DUMP8("%02x ", s_ntt_missing_key_addr, 6);
    tws_ctrl_send_cmd(APP_TWS_CMD_NTT_DELETE_MOBILE_RECORD,
                      s_ntt_missing_key_addr, 6);
    s_ntt_missing_key_pending = false;
}

extern "C" void ntt_tws_delete_mobile_record_sync(
    const uint8_t *mobile_addr)
{
    if (mobile_addr == NULL ||
        ntt_bt_addr_is_tws_peer((const struct bdaddr_t *)mobile_addr))
        return;

    memcpy(s_ntt_missing_key_addr, mobile_addr, 6);
    s_ntt_missing_key_pending = true;
    ++s_ntt_missing_key_events;
    EARBUDS_TRACE(1,
        "[NTT_KEY_MISSING][FIX5] confirmed missing key; pending peer delete events=%u",
        (unsigned)s_ntt_missing_key_events);
    DUMP8("%02x ", mobile_addr, 6);
    ntt_tws_auth_diag_link_check();
}
