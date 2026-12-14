/***************************************************************************
 *
 * Copyright 2015-2021 BES.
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
#ifndef __APP_IBRT_IF_CUSTOM_CMD__
#define __APP_IBRT_IF_CUSTOM_CMD__

#include "app_ibrt_custom_cmd.h"
#include <stdbool.h>
#include <stdint.h>


#define DuAL_EARBUDS_VERSION   "0.9.50"

#define NTT_FW_VER_MAJOR  (DuAL_EARBUDS_VERSION[0] - '0')
#define NTT_FW_VER_MINOR  (DuAL_EARBUDS_VERSION[2] - '0')
#define NTT_FW_VER_PATCH  (((DuAL_EARBUDS_VERSION[4] - '0') * 10) + \
                           (DuAL_EARBUDS_VERSION[5] - '0'))

#define NTT_EARBUD_FW_VERSION_LEN         3
#define NTT_DUAL_EARBUD_FW_VERSION_LEN    6

#define APP_TWS_CMD_PRIO_0       (0x0)
#define APP_TWS_CMD_PRIO_1       (0x1)
#define APP_TWS_CMD_PRIO_2       (0x2)
#define APP_TWS_CMD_PRIO_3       (0x3)
#define APP_TWS_CMD_PRIO_4       (0x4)
#define APP_TWS_CMD_PRIO_5       (0x5)
#define APP_TWS_CMD_PRIO_6       (0x6)
#define APP_TWS_CMD_PRIO_7       (0x7)

#define app_ibrt_custom_cmd_rsp_timeout_handler_null   (0)
#define app_ibrt_custom_cmd_rsp_handler_null           (0)
#define app_ibrt_custom_cmd_rx_handler_null            (0)
#define app_ibrt_custom_cmd_tx_done_handler_null       (0)

typedef enum
{
    APP_IBRT_CUSTOM_CMD_TEST1 = APP_IBRT_CMD_BASE|APP_IBRT_CUSTOM_CMD_PREFIX|0x01,
    APP_IBRT_CUSTOM_CMD_TEST2 = APP_IBRT_CMD_BASE|APP_IBRT_CUSTOM_CMD_PREFIX|0x02,

//-------------------------------------------------------------------------------------------------------
#if  1 //def BESUI_TWS_EN
    APP_TWS_CMD_CAPSENSOR_WEAR = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x03,
    APP_TWS_CMD_SEND_TOTA_BATTERY_LEVEL_CMD = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x04,
    APP_TWS_CMD_SYNC_TOTA_BUTTON_EVENT = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x05,
    APP_TWS_CMD_SEND_TOTA_BATTERY_LEVEL_RSP = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x06,
    APP_TWS_CMD_SYNC_EQ  = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x07,
    APP_TWS_CMD_SYNC_BESSPA  = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x08,
    APP_TWS_CMD_SYNC_DOLBY  = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x09,
    APP_TWS_CMD_PHONE_CONNECT_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x0A,
    APP_TWS_CMD_POWEROFF_SHUTDOWN_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x0B,
    APP_TWS_CMD_BATTERY_LEVEL_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x0C,
#ifdef BESUI_GAME_EN
    APP_TWS_CMD_SWITCH_GAME_MODE_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x0D,
#endif
    APP_TWS_CMD_SWITCH_LED_MODE_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x0E,
    APP_TWS_CMD_BTADDR_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x0F,
    APP_TWS_CMD_CLEAR_PIARLIST_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x10,
    APP_TWS_CMD_SPACE_AUDIO_SYNC_STATUS = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x11,
    APP_TWS_CMD_SET_OPENRECONNET_STATUS = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x12,
#if defined(OTA_BOOT_SYNC_EN)
    APP_TWS_CMD_SYNC_OTABOOT  = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x13,
#endif

#if 1 //def BESUI_COMM_EN
    APP_TWS_CMD_SYNC_SOMETHING   = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x14,

    APP_TWS_CMD_SYNC_MUSIC_EQ    = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x15,
    APP_TWS_CMD_SYNC_BUTTON_MAP  = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x16,
    APP_TWS_CMD_SYNC_BT_NAME     = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x17,
    APP_TWS_CMD_SYNC_COLOR_CODE  = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x18,
    APP_TWS_CMD_SYNC_CASE_STATE  = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x19,
    APP_TWS_CMD_KEY_RECONNECT_REQUEST = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x1A,
    APP_TWS_CMD_GET_PEER_FW_VERSION = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x1B,
    APP_TWS_CMD_SYNC_EQ6_MODE    = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x1C,
    APP_TWS_CMD_NTT_DELETE_MOBILE_RECORD = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x1D,
    APP_TWS_CMD_NTT_A2DP_SLAVE_READY = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x1E,
    APP_TWS_CMD_NTT_LOW_BAT_PROMPT_SYNC = APP_IBRT_CMD_BASE | APP_IBRT_CUSTOM_CMD_PREFIX | 0x1F,
#endif
#endif
//-------------------------------------------------------------------------------------------------------

    //new customer cmd add here
} app_ibrt_custom_cmd_code_e;

typedef struct
{
    uint8_t enable;
    uint8_t original_eq_index;
} NTT_TWS_EQ6_SYNC_T;

typedef struct
{
    uint8_t rsv;
    uint8_t buff[6];
} __attribute__((packed))ibrt_custom_cmd_test_t;

void app_ibrt_customif_cmd_test(ibrt_custom_cmd_test_t *cmd_test);

#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
enum{
    TWS_SYNC_WEAR_M2S       = 0x01,
    TWS_SYNC_WEAR_S2M       = 0x02,
    TWS_SYNC_WEAR_CTRL      = 0x03,
    TWS_SYNC_WEAR_PROMPT    = 0x04,

    TWS_SYNC_WEAR_MAX       = 0xFF,
};
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    NTT_CASE_STATE_UNKNOWN = 0,
    NTT_CASE_STATE_IN_CASE = 1,
    NTT_CASE_STATE_OUT_CASE = 2,
} NTT_CASE_STATE_E;

/*
 * Battery/Pogo debounce 完成後呼叫。
 *
 * in_case:
 *   true  = PLUGIN，耳機入盒
 *   false = PLUGOUT，耳機離盒
 */
void ntt_case_state_sync_local_update(bool in_case);

/*
 * TWS link 建立後可呼叫，將目前狀態重新送給 Peer。
 */
void ntt_case_state_sync_resend(void);

/*
 * 查詢狀態。
 */
NTT_CASE_STATE_E ntt_case_state_get_local(void);
NTT_CASE_STATE_E ntt_case_state_get_peer(void);

bool ntt_case_state_is_local_out(void);
bool ntt_case_state_is_peer_out(void);
bool ntt_case_state_are_both_out(void);

void ntt_key_request_mobile_reconnect(void);
void ntt_tws_delete_mobile_record_sync(const uint8_t *mobile_addr);
bool ntt_low_bat_prompt_tws_send(uint16_t state);

#ifdef __cplusplus
}
#endif

#ifdef BESUI_TWS_EN
void app_ibrt_customif_cmd_sync_battery_level(uint8_t current_level);

void app_ibrt_customif_cmd_sync_poweroff_shutdown(bool poweroff_flag);
#ifdef BESUI_GAME_EN
void app_ibrt_customif_cmd_sync_game_mode(bool switch_game_flag, uint8_t need_set_ame_mode);
#endif
void app_ibrt_customif_cmd_sync_led_mode(uint8_t led_mode, uint8_t call_status);
void app_ibrt_customif_cmd_sync_btaddr(uint8_t *cur_btaddr);
void app_ibrt_customif_cmd_sync_clear_pairlist(bool clear_tws, bool clear_phone);
void app_ibrt_customif_cmd_sync_space_audio_status(bool switch_flag, uint8_t current_status);
void app_ibrt_customif_cmd_sync_set_reconnect_status(uint8_t device_id, uint8_t recon_status);
void twsui_wear_pp_tx(bool role, uint8_t sta);
#endif

/*
 * NTT: Force battery synchronization
 * after TWS connection or reconnection.
 */
void app_ibrt_customif_cmd_sync_battery_level_force(uint8_t current_level);

typedef void(*keymap_load_config_cb)(void);

void app_ibrt_customif_cmd_sync_music_eq(uint8_t index);
void app_ibrt_customif_cmd_sync_eq6_mode(uint8_t enable,uint8_t original_eq_index);
void app_ibrt_customif_cmd_sync_button_map(uint8_t *p_buff, uint16_t length);
void app_ibrt_customifsetbuttonmap_cb(keymap_load_config_cb callback);
void app_ibrt_customif_cmd_sync_bt_name(uint8_t *p_buff, uint16_t length);
void set_tws_peer_battery_percent(uint8_t battery);
uint8_t get_tws_peer_battery_percent(void);
uint8_t app_ibrt_customif_get_tws_peer_battery_level(void);
/* APP-only battery history is owned by the physical ear, not the UI role. */
uint8_t ntt_app_battery_local_apply(uint8_t raw);
void ntt_app_battery_local_reset_for_shutdown(void);
/* APP filter contact state is independent of the reconnect/UI box state. */
void ntt_app_battery_local_case_confirm(bool in_case);
bool ntt_app_battery_local_filter_enabled(void);
/* Implemented in singleWiredUart.cpp; called on existing ADC events. */
void ntt_app_battery_case_contact_check(void);
uint8_t ntt_app_battery_peer_get(void);
void ntt_app_battery_peer_link_lost(void);
/* RAM-only HFP battery balancing latch, transferred with the normal
 * post-role-switch battery synchronization. */
bool ntt_hfp_battery_role_is_armed(void);
void ntt_hfp_battery_role_set_armed(bool armed);
uint8_t app_ibrt_customif_get_tws_peer_box_battery_level(void);
void ntt_master_sync_all_user_settings_to_peer(void);
bool ntt_case_state_is_valid(uint8_t state);
#define NTT_EARBUD_FW_VERSION_LEN    3

void app_ibrt_customif_request_peer_fw_version(void);
bool app_ibrt_customif_get_peer_fw_version(uint8_t version[NTT_EARBUD_FW_VERSION_LEN]);
void app_ibrt_customif_clear_peer_fw_version(void);

#ifdef __cplusplus
extern "C" {
#endif
void ntt_a2dp_sync_ready_reset(void);
void ntt_a2dp_sync_ready_send(uint32_t session);
bool ntt_a2dp_sync_peer_ready(uint32_t session);
#ifdef __cplusplus
}
#endif

#endif
