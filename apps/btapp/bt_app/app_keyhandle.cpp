/***************************************************************************
 *
 * Copyright 2015-2024 BES.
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
#ifndef BLE_ONLY_ENABLED
#include <stdio.h>
#include "cmsis.h"
#include "cmsis_os.h"
#include "app_audio_control.h"
#include "adapter_service.h"
#include "btapp.h"
#include "app_bt.h"
#include "app_hfp.h"
#include "app_keyhandle.h"
#include "app_key.h"
#include "audio_policy.h"
#include "app_media_player.h"
#include "app_bt_media_manager.h"
#if defined(IBRT)
#include "app_ibrt_internal.h"
#include "earbud_profiles_api.h"
#include "earbud_ux_api.h"
#include "bts_tws_if.h"
#if defined(BT_SVC_MODULE_IBRT_ENABLED)
#include "bts_ibrt_tws_switch.h"
#endif
#endif

#if defined(BT_SOURCE)
#include "bt_source.h"
#endif
#if defined(BESUI_TWS_EN) || defined(BESUI_COMM_EN)
#include "besui_common.h"
#endif

extern sco_preempted_time_t sco_preempted_time[BT_DEVICE_NUM];
#ifdef BT_HFP_SUPPORT

#ifdef SUPPORT_SIRI
int open_siri_flag = 0;
void bt_key_handle_siri_key(enum APP_KEY_EVENT_T event)
{
     switch(event)
     {
        case  APP_KEY_EVENT_NONE:
            if(open_siri_flag == 1){
                BTAPP_TRACE(0,"open siri");
                app_hfp_siri_voice(true);
                open_siri_flag = 0;
            } /*else {
                BTAPP_TRACE(0,"evnet none close siri");
                app_ibrt_if_enable_hfp_voice_assistant(false);
            }*/
            break;
        case  APP_KEY_EVENT_LONGLONGPRESS:
        case  APP_KEY_EVENT_UP:
            //BTAPP_TRACE(0,"long long/up/click event close siri");
            //app_ibrt_if_enable_hfp_voice_assistant(false);
            break;
        default:
            BTAPP_TRACE(1,"unregister down key event=%x",event);
            break;
        }
}
#endif

void hfcall_next_sta_handler(uint8_t device_id, hf_event_t event)
{
#if BT_DEVICE_NUM > 1
    btif_hf_channel_t* hf_channel_another = app_bt_get_device(app_bt_manager.hfp_key_handle_another_id)->hf_channel;
    btif_hf_channel_t* hf_channel_curr = app_bt_get_device(app_bt_manager.hfp_key_handle_curr_id)->hf_channel;
    BTAPP_TRACE(3, "(d%x) !!!hfcall_next_sta_handler curr/another_hfp_device %x %x hf_call_next_state %d\n",
        device_id, app_bt_manager.hfp_key_handle_curr_id, app_bt_manager.hfp_key_handle_another_id, app_bt_manager.hf_call_next_state);
    switch(app_bt_manager.hf_call_next_state)
    {
        case HFCALL_NEXT_STA_NULL:
            break;
        case HFCALL_NEXT_STA_ANOTHER_ANSWER:
            if(event == BTIF_HF_EVENT_AUDIO_DISCONNECTED)
            {
                BTAPP_TRACE(0,"NEXT_ACTION = HFP_ANSWER_ANOTHER_CALL\n");
                btif_hf_answer_call(hf_channel_another);
                app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_NULL;
            }
            break;
        case HFCALL_NEXT_STA_ANOTHER_ADDTOEARPHONE:
            if(event == BTIF_HF_EVENT_AUDIO_DISCONNECTED)
            {
                BTAPP_TRACE(0,"NEXT_ACTION = HFP_ANOTHER_ADDTOEARPHONE\n");
                btif_hf_create_audio_link(hf_channel_another);
                app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_NULL;
            }
            break;
        case HFCALL_NEXT_STA_CURR_ANSWER:
             BTAPP_TRACE(0,"NEXT_ACTION = HF_CURRENT_ANSWER\n");
             btif_hf_answer_call(hf_channel_curr);
             app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_NULL;
        break;
    }
#endif
}

#endif /* BT_HFP_SUPPORT */

#ifdef BT_AVRCP_SUPPORT

void app_bt_a2dp_send_set_abs_volume(uint8_t device_id, uint8_t volume)
{
    struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

    if (!curr_device)
    {
        return;
    }

    btif_avrcp_ct_set_absolute_volume(curr_device->avrcp_channel, volume);
}

#endif /* BT_AVRCP_SUPPORT */

#ifdef BT_TEST_CURRENT_KEY
extern "C" void hal_intersys_wakeup_btcore(void);
void bt_drv_i2v_enable_sleep_for_bt_access(void);
void bt_drv_accessmode_switch_test(void)
{
    static uint8_t access_mode=0;

    app_bt_set_access_mode(access_mode);

    if(access_mode ==0)
    {
        access_mode = 2;
    }
    else if(access_mode == 2)
    {
        access_mode= 3;
    }
    else if(access_mode == 3)
    {
        access_mode= 0;
    }
}
#endif


#if defined(BT_SOURCE)
void bt_key_handle_source_func_key(enum APP_KEY_EVENT_T event)
{
    uint8_t connected_source_count = 0;
    BTAPP_TRACE(2,"%s,%d",__FUNCTION__,event);
    switch(event)
    {
        case  APP_KEY_EVENT_UP:
        case  APP_KEY_EVENT_CLICK:
            connected_source_count = app_bt_source_count_connected_device();
            if (connected_source_count < BT_SOURCE_DEVICE_NUM)
            {
                app_bt_source_search_device();
            }
            break;
        case APP_KEY_EVENT_LONGPRESS:
#if defined(BT_HFP_AG_ROLE)
            app_hfp_ag_toggle_audio_link();
#endif
            break;
        case APP_KEY_EVENT_DOUBLECLICK:
            app_a2dp_source_toggle_stream(app_bt_source_get_current_a2dp());
            break;
        case APP_KEY_EVENT_TRIPLECLICK:
            app_a2dp_source_start_stream(app_bt_source_get_current_a2dp());
            break;
        default:
            BTAPP_TRACE(1,"unregister down key event=%x",event);
            break;
    }
}
#endif



HFCALL_MACHINE_ENUM app_get_hfcall_machine(void)
{
#ifdef BT_HFP_SUPPORT
    HFCALL_MACHINE_ENUM status = HFCALL_MACHINE_NUM;
    int current_device_id = app_bt_audio_get_hfp_device_for_user_action();
    struct BT_DEVICE_T* curr_device = app_bt_get_device(current_device_id);
    bt_hfp_call_setup_t    current_callSetup  = curr_device->hfchan_callSetup;
    bt_hfp_call_active_t   current_call       = curr_device->hfchan_call;
    bt_hfp_call_held_t current_callheld   = curr_device->hf_callheld;
    bt_audio_state_t      current_audioState = curr_device->hf_audio_state;

#if BT_DEVICE_NUM > 1
    int another_device_id = app_bt_audio_get_another_hfp_device_for_user_action(current_device_id);
    curr_device = app_bt_get_device(another_device_id);
    bt_hfp_call_setup_t    another_callSetup  = curr_device->hfchan_callSetup;
    bt_hfp_call_active_t   another_call       = curr_device->hfchan_call;
    bt_hfp_call_held_t another_callheld   = curr_device->hf_callheld;
    bt_audio_state_t      another_audioState = curr_device->hf_audio_state;
#endif

    app_bt_hfp_state_checker();

#if BT_DEVICE_NUM < 2
    // current AG is idle.
    if( current_callSetup ==BT_HFP_CALL_SETUP_NONE &&
        current_call == BT_HFP_CALL_NONE
#ifndef BESUI_KEY_EN
     && current_audioState == BT_HFP_AUDIO_DISCON
#endif
     )
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_IDLE!!!!");
#ifdef BESUI_KEY_EN
        status = HFCALL_MACHINE_CURRENT_AUDIO;
#if BT_DEVICE_NUM > 1
        if(another_audioState == BT_HFP_AUDIO_DISCON && current_audioState == BT_HFP_AUDIO_DISCON)
#else
        if(current_audioState == BT_HFP_AUDIO_DISCON)
#endif
        {
            status = HFCALL_MACHINE_CURRENT_IDLE;
        }
#else
        status = HFCALL_MACHINE_CURRENT_IDLE;
#endif
    }
    // current AG is incomming.
    else if( current_callSetup == BT_HFP_CALL_SETUP_IN &&
             current_call == BT_HFP_CALL_NONE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_INCOMMING!!!!");
        status = HFCALL_MACHINE_CURRENT_INCOMMING;
    }
    // current AG is outgoing.
    else if( (current_callSetup >= BT_HFP_CALL_SETUP_OUT) &&
        current_call == BT_HFP_CALL_NONE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_OUTGOING!!!!");
        status = HFCALL_MACHINE_CURRENT_OUTGOING;
    }
    // current AG is calling.
    else if( (current_callSetup ==BT_HFP_CALL_SETUP_NONE) &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld != BT_HFP_CALL_HELD_ACTIVE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_CALLING!!!!");
        status = HFCALL_MACHINE_CURRENT_CALLING;
    }
    // current AG is 3way incomming.
    else if( current_callSetup ==BT_HFP_CALL_SETUP_IN &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld == BT_HFP_CALL_HELD_NONE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_3WAY_INCOMMING!!!!");
        status = HFCALL_MACHINE_CURRENT_3WAY_INCOMMING;
    }
    // current AG is 3way hold calling.
    else if( current_callSetup ==BT_HFP_CALL_SETUP_NONE &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld == BT_HFP_CALL_HELD_ACTIVE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING!!!!");
        status = HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING;
    }
    else
    {
        BTAPP_TRACE(0,"current hfcall machine status is not found!!!!!!");
    }
#else
    // current AG is idle , another AG is idle.
    if( current_callSetup ==BT_HFP_CALL_SETUP_NONE &&
        current_call == BT_HFP_CALL_NONE &&
#ifndef BESUI_KEY_EN
        current_audioState == BT_HFP_AUDIO_DISCON &&
#endif
        another_callSetup==BT_HFP_CALL_SETUP_NONE &&
        another_call == BT_HFP_CALL_NONE 
#ifndef BESUI_KEY_EN
     && another_audioState == BT_HFP_AUDIO_DISCON
#endif
     )
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE!!!!");
#ifdef BESUI_KEY_EN
        status = (HFCALL_MACHINE_ENUM)HFCALL_MACHINE_CURRENT_AUDIO_OR_ANOTHER_AUDIO;

        if(another_audioState == BT_HFP_AUDIO_DISCON && current_audioState == BT_HFP_AUDIO_DISCON)
        {
            status = HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE;
        }
#else
        status = HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE;
#endif
    }
    // current AG is on incomming , another AG is idle.
    else if( current_callSetup == BT_HFP_CALL_SETUP_IN &&
             current_call == BT_HFP_CALL_NONE &&
             another_callSetup==BT_HFP_CALL_SETUP_NONE &&
             another_call == BT_HFP_CALL_NONE &&
             another_audioState == BT_HFP_AUDIO_DISCON  )
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_IDLE!!!!");
        status = HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_IDLE;
#ifdef USER_QUICK_SWITCH_EN
        if(app_bt_manager.curr_playing_a2dp_id != BT_DEVICE_INVALID_ID)
        {
            if(current_audioState == BT_HFP_AUDIO_DISCON &&
               another_device_id == app_bt_manager.curr_playing_a2dp_id &&
               app_bt_device_is_computer(app_bt_manager.curr_playing_a2dp_id))
            {
                status = HFCALL_MACHINE_CURRENT_INCOMING_ANOTHER_PC_STREAMING;
            }
        }
#endif
    }
    // current AG is on outgoing , another AG is idle.
    else if( current_callSetup >= BT_HFP_CALL_SETUP_OUT &&
            current_call == BT_HFP_CALL_NONE &&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_NONE &&
            another_audioState == BT_HFP_AUDIO_DISCON  )
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_OUTGOING_ANOTHER_IDLE!!!!");
        status = HFCALL_MACHINE_CURRENT_OUTGOING_ANOTHER_IDLE;
    }
    // current AG is on calling , another AG is idle.
    else if( current_callSetup == BT_HFP_CALL_SETUP_NONE &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld != BT_HFP_CALL_HELD_ACTIVE&&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_NONE &&
            another_audioState == BT_HFP_AUDIO_DISCON  )
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_IDLE!!!!");
        status = HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_IDLE;
#ifdef USER_QUICK_SWITCH_EN
        if(app_bt_manager.curr_playing_a2dp_id != BT_DEVICE_INVALID_ID)
        {
            if(current_audioState == BT_HFP_AUDIO_DISCON &&
               another_device_id == app_bt_manager.curr_playing_a2dp_id &&
               app_bt_device_is_computer(app_bt_manager.curr_playing_a2dp_id))
            {
                status = HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_PC_STREAMING;
            }
        }
#endif
    }
    // current AG is 3way incomming , another AG is idle.
    else if( current_callSetup ==BT_HFP_CALL_SETUP_IN &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld == BT_HFP_CALL_HELD_NONE&&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_NONE &&
            another_audioState == BT_HFP_AUDIO_DISCON   )
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_3WAY_INCOMMING_ANOTHER_IDLE!!!!");
        status = HFCALL_MACHINE_CURRENT_3WAY_INCOMMING_ANOTHER_IDLE;
    }
    // current AG is 3way hold calling , another AG is without connecting.
    else if( current_callSetup ==BT_HFP_CALL_SETUP_NONE &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld == BT_HFP_CALL_HELD_ACTIVE &&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_NONE &&
            another_audioState == BT_HFP_AUDIO_DISCON   )
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING_ANOTHER_IDLE!!!!");
        status = HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING_ANOTHER_IDLE;
    }
    else if(current_callSetup ==BT_HFP_CALL_SETUP_NONE &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld == BT_HFP_CALL_HELD_NO_ACTIVE &&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_NONE &&
            another_audioState == BT_HFP_AUDIO_DISCON)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MECHINE_CURRENT_3WAY_HOLD_ANOTHER_IDLE!!!!");
        status = HFCALL_MECHINE_CURRENT_3WAY_HOLD_ANOTHER_IDLE;
    }
    // current AG is incomming , another AG is incomming too.
    else if( current_callSetup == BT_HFP_CALL_SETUP_IN &&
            current_call == BT_HFP_CALL_NONE &&
            current_callheld == BT_HFP_CALL_HELD_NONE&&
            another_callSetup == BT_HFP_CALL_SETUP_IN &&
            another_call == BT_HFP_CALL_NONE &&
            another_callheld == BT_HFP_CALL_HELD_NONE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_INCOMMING!!!!");
        status = HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_INCOMMING;
    }
    // current AG is ingcomming , another AG is outgoing too.
    else if( current_callSetup == BT_HFP_CALL_SETUP_IN &&
            current_call == BT_HFP_CALL_NONE &&
            current_callheld == BT_HFP_CALL_HELD_NONE&&
            another_callSetup >= BT_HFP_CALL_SETUP_OUT &&
            another_call == BT_HFP_CALL_NONE &&
            another_callheld == BT_HFP_CALL_HELD_NONE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_OUTGOING!!!!");
        status = HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_OUTGOING;
    }
	// current AG is calling , another AG is incomming.(just for PC case)
	else if(current_callSetup == BT_HFP_CALL_SETUP_IN &&
            current_call == BT_HFP_CALL_NONE &&
            current_callheld == BT_HFP_CALL_HELD_NONE &&
            another_call == BT_HFP_CALL_NONE &&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_audioState == BT_HFP_AUDIO_CON)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_INCOMMING!!!!");
        status = HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_CALLING;
    }
    // current AG is on calling , another AG calling changed to phone.
    else if( current_callSetup == BT_HFP_CALL_SETUP_NONE &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld == BT_HFP_CALL_HELD_NONE&&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_ACTIVE &&
            another_callheld == BT_HFP_CALL_HELD_NONE&&
            another_audioState == BT_HFP_AUDIO_DISCON)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_CHANGETOPHONE!!!!");
        status = HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_CHANGETOPHONE;
    }
    // current AG is on calling , another AG calling is hold.
    else if( current_callSetup == BT_HFP_CALL_SETUP_NONE &&
            current_call == BT_HFP_CALL_ACTIVE &&
            current_callheld == BT_HFP_CALL_HELD_NONE&&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_ACTIVE &&
            another_callheld == BT_HFP_CALL_HELD_ACTIVE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_HOLD!!!!");
        status = HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_HOLD;
    }
    //current AG is on incoming,another AG is calling.
    else if(current_callSetup == BT_HFP_CALL_SETUP_IN &&
            current_call == BT_HFP_CALL_NONE &&
            current_callheld == BT_HFP_CALL_HELD_NONE &&
            another_callSetup == BT_HFP_CALL_SETUP_NONE &&
            another_call == BT_HFP_CALL_ACTIVE &&
            another_callheld == BT_HFP_CALL_HELD_NONE)
    {
        BTAPP_TRACE(0,"current hfcall machine status is HFCALL_MACHINE_CURRENT_INCOMING_ANOTHER_CALLING!!!!");
        status = HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_CALLING;
    }
    else
    {
        BTAPP_TRACE(0,"current hfcall machine status is not found!!!!!!");
    }
#endif
    BTAPP_TRACE(0,"%s status is %d",__func__,status);
    return status;
#else
    return HFCALL_MACHINE_CURRENT_IDLE;
#endif /* BT_HFP_SUPPORT */
}


void app_bt_a2dp_send_key_request(uint8_t device_id, uint8_t a2dp_key)
{
    struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

    if (!curr_device)
    {
        return;
    }

#ifdef BQB_PTS_TEST
    // AVRCP CT PTH/PTT: permit only PLAY/PAUSE without an A2DP stream.
    // Keep the normal release path and all other keys unchanged.
    const bool bqb_play_pause = (a2dp_key == AVRCP_KEY_PLAY ||
                                 a2dp_key == AVRCP_KEY_PAUSE);
    if (!curr_device->a2dp_conn_flag && bqb_play_pause &&
        !curr_device->acl_is_connected)
    {
        BTAPP_TRACE(1, "[NTT_BQB_AVRCP] ACL not connected dev=%d", device_id);
        return;
    }
    if (!curr_device->a2dp_conn_flag && !bqb_play_pause)
#else
    if(!curr_device->a2dp_conn_flag)
#endif
    {
        BTAPP_TRACE(1, "%s a2dp is not connected", __func__);
        return;
    }

    if (!btif_avrcp_is_control_channel_connected(curr_device->avrcp_channel))
    {
        BTAPP_TRACE(2, "%s avrcp_key %d avrcp is not connected", __func__, a2dp_key);
        return;
    }

#ifdef BT_SVC_MODULE_IBRT_ENABLED
    bts_ibrt_conn_rs_task_set(RS_TASK_AVRCP_KEY, 2000);
#endif

    switch(a2dp_key)
    {
        case AVRCP_KEY_STOP:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_STOP %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_STOP,TRUE);
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_STOP,FALSE);
            curr_device->a2dp_play_pause_flag = 0;
            break;
        case AVRCP_KEY_PLAY:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_PLAY press %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_PLAY,TRUE);
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_PLAY,FALSE);
#if defined(A2DP_STREAM_DETECT_NO_DECODE )
            curr_device->stream_detect.mute_sample_count = 0;
#endif // A2DP_STREAM_DETECT_NO_DECODE
            curr_device->a2dp_play_pause_flag = 1;
            break;
        case AVRCP_KEY_PAUSE:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_PAUSE press %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_PAUSE,TRUE);
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_PAUSE,FALSE);
#if defined(A2DP_STREAM_DETECT_NO_DECODE )
            curr_device->stream_detect.normal_sample_count = 0;
#endif // A2DP_STREAM_DETECT_NO_DECODE
            curr_device->a2dp_play_pause_flag = 0;
            break;
        case AVRCP_KEY_FORWARD:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_FORWARD %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_FORWARD,TRUE);
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_FORWARD,FALSE);
            curr_device->a2dp_play_pause_flag = 1;
            break;
        case AVRCP_KEY_BACKWARD:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_BACKWARD %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_BACKWARD,TRUE);
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_BACKWARD,FALSE);
            curr_device->a2dp_play_pause_flag = 1;
            break;
        case AVRCP_KEY_VOLUME_UP:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_VOLUME_UP %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_VOLUME_UP,TRUE);
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_VOLUME_UP,FALSE);
            break;
        case AVRCP_KEY_VOLUME_DOWN:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_VOLUME_DOWN %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_VOLUME_DOWN,TRUE);
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_VOLUME_DOWN,FALSE);
            break;
        case AVRCP_KEY_FAST_FORWARD_START:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_FAST_FORWARD %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_FAST_FORWARD,TRUE);
            break;
        case AVRCP_KEY_FAST_FORWARD_STOP:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_FAST_FORWARD_STOP %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_FAST_FORWARD,FALSE);
            break;
        case AVRCP_KEY_REWIND_START:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_REWIND_START %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_REWIND,TRUE);
            break;
        case AVRCP_KEY_REWIND_STOP:
            BTAPP_TRACE(2, "(d%x) avrcp_key = AVRCP_KEY_REWIND_STOP %p", device_id, __builtin_return_address(0));
            btif_avrcp_set_panel_key(curr_device->avrcp_channel,BTIF_AVRCP_POP_REWIND,FALSE);
            break;
        default :
            break;
    }
}


#ifdef BESUI_TWS_EN
a2dp_stream_t * app_bt_get_mobile_a2dp_stream(uint32_t deviceId);
#endif
extern void a2dp_handleKey(uint8_t a2dp_key)
{
    uint8_t a2dp_id = app_bt_audio_get_curr_a2dp_device();
    struct BT_DEVICE_T* curr_device = NULL;

    BTAPP_TRACE(2,"!!!a2dp_handleKey curr a2dp device %x last_paused_device %x", a2dp_id, app_bt_manager.a2dp_last_paused_device);
#ifdef USER_COMPUTER_STREAMING_DYNAMIC
    BESUI_TRACE(0, "%s, a2dp_key = 0x%02X", __func__, a2dp_key);
    if (a2dp_key == AVRCP_KEY_PLAY || a2dp_key == AVRCP_KEY_PAUSE)
    {
        uictl.mute_det_timeout = 50000;
    }
#endif
    if (a2dp_key == AVRCP_KEY_PLAY && app_bt_manager.a2dp_last_paused_device != BT_DEVICE_INVALID_ID)
    {
#ifdef BESUI_TWS_EN
#if (BT_DEVICE_NUM > 1)
        if((btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_1)) == BT_A2DP_STREAM_STATE_STREAMING)
        &&(btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_2)) == BT_A2DP_STREAM_STATE_STREAMING))
        {
            a2dp_id = app_bt_audio_get_curr_a2dp_device();
        }
        else
        {
            if (btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_1)) == BT_A2DP_STREAM_STATE_STREAMING)
                a2dp_id = BT_DEVICE_ID_1;
            else if (btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_2)) == BT_A2DP_STREAM_STATE_STREAMING)
                a2dp_id = BT_DEVICE_ID_2;
            else
                a2dp_id = app_bt_manager.a2dp_last_paused_device; // only select last paused device when it still connected
        }
#else
        a2dp_id = app_bt_audio_get_curr_a2dp_device();
#endif
#else
        if (app_bt_get_device(app_bt_manager.a2dp_last_paused_device)->a2dp_conn_flag)
        {
            a2dp_id = app_bt_manager.a2dp_last_paused_device; // only select last paused device when it still connected
        }
#endif
    }

    curr_device = app_bt_get_device(a2dp_id);

    if(!curr_device->a2dp_conn_flag)
    {
        BTAPP_TRACE(0,"a2dp is not connected:a2dp_conn_flag=0");
        return;
    }

    if (!btif_avrcp_is_control_channel_connected(curr_device->avrcp_channel))
    {
        BTAPP_TRACE(1, "avrcp_key %d the channel is not connected", a2dp_key);
        return;
    }

    if (a2dp_key == AVRCP_KEY_PAUSE)
    {
#ifdef BESUI_TWS_EN
#if (BT_DEVICE_NUM > 1)
        if((btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_1)) == BT_A2DP_STREAM_STATE_STREAMING)
        &&(btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_2)) == BT_A2DP_STREAM_STATE_STREAMING))
        {
            a2dp_id = app_bt_audio_get_curr_a2dp_device();
        }
        else
        {
            if (btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_1)) == BT_A2DP_STREAM_STATE_STREAMING)
                a2dp_id = BT_DEVICE_ID_1;
            else if (btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(BT_DEVICE_ID_2)) == BT_A2DP_STREAM_STATE_STREAMING)
                a2dp_id = BT_DEVICE_ID_2;
            else
                a2dp_id = app_bt_manager.a2dp_last_paused_device; // only select last paused device when it still connected
        }
#else
        a2dp_id = app_bt_audio_get_curr_a2dp_device();
#endif
#else
        app_bt_manager.a2dp_last_paused_device = a2dp_id;
#endif
    }
    else
    {
        app_bt_manager.a2dp_last_paused_device = BT_DEVICE_INVALID_ID;
    }

    app_bt_a2dp_send_key_request(a2dp_id, a2dp_key);
}

void app_key_handle_pause_music_on_pogo_in(void)
{
    uint8_t a2dp_id = app_bt_audio_get_curr_a2dp_device();

    if (a2dp_id == BT_DEVICE_INVALID_ID)
    {
        BTAPP_TRACE(0, "[POGO_IN][MUSIC] no current a2dp device");
        return;
    }

    struct BT_DEVICE_T *curr_device = app_bt_get_device(a2dp_id);

    if (curr_device == NULL)
    {
        BTAPP_TRACE(0, "[POGO_IN][MUSIC] device is null");
        return;
    }

    if (!curr_device->a2dp_conn_flag)
    {
        BTAPP_TRACE(1, "[POGO_IN][MUSIC] a2dp not connected, device=%d", a2dp_id);
        return;
    }

#ifdef BESUI_TWS_EN
    if (btif_a2dp_get_stream_state(app_bt_get_mobile_a2dp_stream(a2dp_id)) != BT_A2DP_STREAM_STATE_STREAMING)
    {
        BTAPP_TRACE(1, "[POGO_IN][MUSIC] not streaming, device=%d", a2dp_id);
        return;
    }
#endif

    BTAPP_TRACE(1, "[POGO_IN][MUSIC] pause music, device=%d", a2dp_id);

    a2dp_handleKey(AVRCP_KEY_PAUSE);
}

void hfp_handle_key(uint8_t hfp_key)
{
#ifdef BT_HFP_SUPPORT
    app_bt_manager.hfp_key_handle_curr_id = app_bt_audio_get_hfp_device_for_user_action();
    btif_hf_channel_t* hf_channel_curr = app_bt_get_device(app_bt_manager.hfp_key_handle_curr_id)->hf_channel;
#if BT_DEVICE_NUM > 1
    app_bt_manager.hfp_key_handle_another_id = app_bt_audio_get_another_hfp_device_for_user_action(app_bt_manager.hfp_key_handle_curr_id);
    btif_hf_channel_t* hf_channel_another = app_bt_get_device(app_bt_manager.hfp_key_handle_another_id)->hf_channel;
#endif

    switch(hfp_key)
    {
        case HFP_KEY_ANSWER_CALL:
            ///answer a incomming call
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_ANSWER_CALL\n");
            btif_hf_answer_call(hf_channel_curr);
            break;
        case HFP_KEY_HANGUP_CALL:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_HANGUP_CALL\n");
            btif_hf_hang_up_call(hf_channel_curr);
            break;
        case HFP_KEY_REDIAL_LAST_CALL:
            ///redail the last call
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_REDIAL_LAST_CALL\n");
            btif_hf_redial_call(hf_channel_curr);
            break;
        case HFP_KEY_CHANGE_TO_PHONE:
            ///remove sco and voice change to phone
            if(app_bt_is_hfp_audio_on())
            {
                BTAPP_TRACE(0,"hfp_key = HFP_KEY_CHANGE_TO_PHONE\n");
                btif_hf_disc_audio_link(hf_channel_curr);
            }
            break;
        case HFP_KEY_ADD_TO_EARPHONE:
            ///add a sco and voice change to earphone
            if(!app_bt_is_hfp_audio_on())
            {
                BTAPP_TRACE(0,"hfp_key = HFP_KEY_ADD_TO_EARPHONE ver:%x\n",  btif_hf_get_version(hf_channel_curr));
                btif_hf_create_audio_link(hf_channel_curr);
            }
            break;
        case HFP_KEY_MUTE:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_MUTE\n");
            app_bt_manager.hf_tx_mute_flag = 1;
            break;
        case HFP_KEY_CLEAR_MUTE:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_CLEAR_MUTE\n");
            app_bt_manager.hf_tx_mute_flag = 0;
            break;
        case HFP_KEY_THREEWAY_HOLD_AND_ANSWER:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_THREEWAY_HOLD_AND_ANSWER\n");
            btif_hf_call_hold(hf_channel_curr, BTIF_HF_HOLD_HOLD_ACTIVE_CALLS, 0);
            break;
        case HFP_KEY_THREEWAY_HANGUP_AND_ANSWER:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_THREEWAY_HOLD_SWAP_ANSWER\n");
            btif_hf_call_hold(hf_channel_curr, BTIF_HF_HOLD_RELEASE_ACTIVE_CALLS, 0);
            break;
        case HFP_KEY_THREEWAY_HOLD_REL_INCOMING:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_THREEWAY_HOLD_REL_INCOMING\n");
            btif_hf_call_hold(hf_channel_curr, BTIF_HF_HOLD_RELEASE_HELD_CALLS, 0);
            break;
#if BT_DEVICE_NUM > 1
        case HFP_KEY_DUAL_HF_HANGUP_ANOTHER:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_DUAL_HF_HANGUP_ANOTHER\n");
            btif_hf_hang_up_call(hf_channel_another);
            break;
        case HFP_KEY_DUAL_HF_HANGUP_CURR_ANSWER_ANOTHER:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_DUAL_HF_HANGUP_CURR_ANSWER_ANOTHER\n");
            btif_hf_hang_up_call(hf_channel_curr);
            app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_ANOTHER_ANSWER;
            break;
        case HFP_KEY_DUAL_HF_HOLD_CURR_ANSWER_ANOTHER:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_DUAL_HF_HOLD_CURR_ANSWER_ANOTHER\n");
            break;
        case HFP_KEY_DUAL_HF_CHANGETOPHONE_ANSWER_ANOTHER:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_DUAL_HF_CHANGETOPHONE_ANSWER_ANOTHER\n");
            btif_hf_disc_audio_link(hf_channel_curr);
            app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_ANOTHER_ANSWER;
            break;
        case HFP_KEY_DUAL_HF_CHANGETOPHONE_ANOTHER_ADDTOEARPHONE:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_DUAL_HF_CHANGETOPHONE_ANOTHER_ADDTOEARPHONE\n");
            btif_hf_disc_audio_link(hf_channel_curr);
            app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_ANOTHER_ADDTOEARPHONE;
            break;
        case HFP_KEY_DUAL_HF_HANGUP_ANOTHER_ADDTOEARPHONE:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_DUAL_HF_HANGUP_ANOTHER_ADDTOEARPHONE\n");
            btif_hf_hang_up_call(hf_channel_curr);
            app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_ANOTHER_ADDTOEARPHONE;
            break;
        case HFP_KEY_DUAL_HF_CHANGETOPHONE_ANSWER_CURR:
            BTAPP_TRACE(0,"hfp_key = HFP_KEY_DUAL_HF_CHANGETOPHONE_ANSWER_CURR\n");
            btif_hf_disc_audio_link(hf_channel_another);
            if (app_bt_manager.config.reject_sco_req_within_a_certain_time_after_it_be_preempted)
            {
                sco_preempted_time[app_bt_manager.hfp_key_handle_another_id].time_valid = true;
                sco_preempted_time[app_bt_manager.hfp_key_handle_another_id].time_of_sco_preempted = hal_sys_timer_get();
            }
            app_bt_manager.hf_call_next_state = HFCALL_NEXT_STA_CURR_ANSWER;
            break;
#endif
        default :
            break;
    }
#endif /* BT_HFP_SUPPORT */
}

void bes_bt_a2dp_key_handler(uint8_t a2dp_key)
{
#ifndef BLE_ONLY_ENABLED
    a2dp_handleKey(a2dp_key);
#endif
}

void bes_bt_hfp_key_handler(uint8_t hfp_key)
{
#ifndef BLE_ONLY_ENABLED
    hfp_handle_key(hfp_key);
#endif
}

void bt_key_handle_customer_volume(void)
{
#if defined(IBRT)
    if(bts_tws_if_is_nv_master())
    {
    	BTAPP_TRACE(0,"%s Master volume up!!", __func__);
        app_audio_control_streaming_volume_up();
    }
    else
    {
    	BTAPP_TRACE(0,"%s volume down!!", __func__);
        app_audio_control_streaming_volume_down();
    }
#endif
}

void app_key_click_handle_bt_func(void)
{
    HFCALL_MACHINE_ENUM hfcall_machine = app_get_hfcall_machine();
    POSSIBLY_UNUSED struct BT_DEVICE_T* a2dp_device = app_bt_get_device(app_bt_audio_get_curr_a2dp_device());
    BTAPP_TRACE(0,"goc click %s hfcall_machine=%d", __func__, hfcall_machine);
    switch(hfcall_machine)
    {
#ifdef BT_AVRCP_SUPPORT
        case HFCALL_MACHINE_CURRENT_IDLE:
        {
            if(a2dp_device && (a2dp_device->a2dp_play_pause_flag == 0)){
                a2dp_handleKey(AVRCP_KEY_PLAY);
            }else{
                a2dp_handleKey(AVRCP_KEY_PAUSE);
            }
        }
        break;
#if BT_DEVICE_NUM > 1
        case HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE:
        {
            if(a2dp_device && (a2dp_device->a2dp_play_pause_flag == 0)){
                a2dp_handleKey(AVRCP_KEY_PLAY);
            }else{
                a2dp_handleKey(AVRCP_KEY_PAUSE);
            }
        }
        break;
#endif
#endif /* BT_AVRCP_SUPPORT */
#ifdef BT_HFP_SUPPORT
        case HFCALL_MACHINE_CURRENT_INCOMMING:
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_IDLE:
           hfp_handle_key(HFP_KEY_ANSWER_CALL);
        break;
#if 0 //goodocom UI requirments single kick
        case HFCALL_MACHINE_CURRENT_OUTGOING:
            hfp_handle_key(HFP_KEY_HANGUP_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_CALLING:
            hfp_handle_key(HFP_KEY_HANGUP_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_INCOMMING:
            hfp_handle_key(HFP_KEY_THREEWAY_HANGUP_AND_ANSWER);
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING:
            hfp_handle_key(HFP_KEY_THREEWAY_HOLD_AND_ANSWER);
        break;
#endif

#if BT_DEVICE_NUM > 1 && defined(BT_ONE_BRING_TWO)
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_ANSWER_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_OUTGOING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_HANGUP_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_HANGUP_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_INCOMMING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_THREEWAY_HANGUP_AND_ANSWER);
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_THREEWAY_HOLD_AND_ANSWER);
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_INCOMMING:
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_OUTGOING:
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_CHANGETOPHONE:
            hfp_handle_key(HFP_KEY_DUAL_HF_HANGUP_ANOTHER_ADDTOEARPHONE);
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_HOLD:
            hfp_handle_key(HFP_KEY_DUAL_HF_HANGUP_CURR_ANSWER_ANOTHER);
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_CALLING:
            hfp_handle_key(HFP_KEY_DUAL_HF_CHANGETOPHONE_ANSWER_CURR);
        break;
        case HFCALL_MECHINE_CURRENT_3WAY_HOLD_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_THREEWAY_HANGUP_AND_ANSWER);
        break;
#endif
#endif /* BT_HFP_SUPPORT */
        default:
        break;
    }
}

void app_key_doubleclick_handle_bt_func(void)
{
    BTAPP_TRACE(0,"%s enter",__func__);

    HFCALL_MACHINE_ENUM hfcall_machine = app_get_hfcall_machine();


    BTAPP_TRACE(0,"goc %s hfcall_machine=%d", __func__, hfcall_machine);

#ifdef SUPPORT_SIRI
    if(open_siri_flag)
    {
    	open_siri_flag = 0;
        app_hfp_siri_voice(false);
        return;
    }
#endif
    switch(hfcall_machine)
    {
        case HFCALL_MACHINE_CURRENT_IDLE:
        case HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE:
#ifdef BT_HID_DEVICE
            app_hid_device_send_capture();
#else
            //bt_key_handle_customer_doubleclick();
            BTAPP_TRACE(0,"::goc next song double hf idle");
            app_audio_control_media_forward();
#endif
        break;
#ifdef BT_HFP_SUPPORT
        case HFCALL_MACHINE_CURRENT_INCOMMING:
            //bt_key_handle_call(CALL_STATE_INCOMING);
        //break;
        case HFCALL_MACHINE_CURRENT_OUTGOING:
        case HFCALL_MACHINE_CURRENT_OUTGOING_ANOTHER_IDLE:
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_IDLE:
            bt_key_handle_call(CALL_STATE_OUTGOING);
        break;
        case HFCALL_MACHINE_CURRENT_CALLING:
        case HFCALL_MACHINE_CURRENT_3WAY_INCOMMING:
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_IDLE:
            bt_key_handle_call(CALL_STATE_ACTIVE);
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING:
        break;
#if BT_DEVICE_NUM > 1 && defined(BT_ONE_BRING_TWO)
        case HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE:
#ifdef BT_HID_DEVICE
            app_hid_device_send_capture();
#else
            bt_key_handle_customer_doubleclick();
#endif
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_IDLE:
        break;
        case HFCALL_MACHINE_CURRENT_OUTGOING_ANOTHER_IDLE:
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_IDLE:
            if(app_bt_manager.hf_tx_mute_flag == 0){
                hfp_handle_key(HFP_KEY_MUTE);
            }else{
                hfp_handle_key(HFP_KEY_CLEAR_MUTE);
            }
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_INCOMMING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_THREEWAY_HOLD_REL_INCOMING);
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING_ANOTHER_IDLE:
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_INCOMMING:
            hfp_handle_key(HFP_KEY_ANSWER_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_OUTGOING:
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_CHANGETOPHONE:
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_HOLD:
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_CALLING:
            hfp_handle_key(HFP_KEY_ANSWER_CALL);
        break;
#endif
#endif /* BT_HFP_SUPPORT */
        default:
        break;
    }
}

void app_key_tripleclick_handle_bt_func(void)
{
    BTAPP_TRACE(0,"%s enter",__func__);
    CALL_STATE_E call_state = app_bt_get_call_state();
//  PLAYBACK_INFO_T* playback_info = app_bt_get_music_playback_info();
    BTAPP_TRACE(0,"goc %s call_state=%d", __func__, call_state);
    if(call_state == CALL_STATE_IDLE)
    {
        BTAPP_TRACE(0,"::goc backward song triple hf idle");
        app_audio_control_media_backward();
//        switch(playback_info->playback_status)
//        {
//            case IDLE:
//            case PAUSED:
//                app_hfp_siri_voice(true);
//                break;
//            case PLAYING:
//                {
//                    app_audio_control_media_pause();
//                    app_hfp_siri_voice(true);
//                }
//                break;
//            default:
//                break;
//        }
    }
}

void app_key_longpress_handle_bt_func(void)
{
    BTAPP_TRACE(0,"%s enter",__func__);
    HFCALL_MACHINE_ENUM hfcall_machine = app_get_hfcall_machine();
#ifdef SUPPORT_SIRI
    open_siri_flag=0;
#endif

#ifndef FPGA
    //media_PlayAudio(AUD_ID_BT_WARNING, 0);
    media_PlayAudio(AUDIO_ID_BT_ALEXA_START, 0);
    
#endif

    BTAPP_TRACE(0,"goc %s hfcall_machine=%d", __func__, hfcall_machine);
    switch(hfcall_machine)
    {
        case HFCALL_MACHINE_CURRENT_IDLE:
        case HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE:
        default:
        {
            //bt_key_handle_customer_volume();
#ifdef BT_PBAP_SUPPORT
            app_bt_pbap_client_test();
#endif

#ifdef BT_MAP_SUPPORT
            bt_map_client_test(&app_bt_get_device(BT_DEVICE_ID_1)->remote);
#endif

#ifdef SUPPORT_SIRI
            if(open_siri_flag == 0 )
            {
                if( 0 == app_hfp_siri_voice(true))
                {
                    open_siri_flag = 1;
                    BTAPP_TRACE(0,"goc %s Enable voiceRecognition", __func__);
                }
            }
            break;
#endif

#if HF_CUSTOM_FEATURE_SUPPORT & HF_CUSTOM_FEATURE_SIRI_REPORT
#error HF_CUSTOM_FEATURE_SIRI_REPORT
            if(open_siri_flag == 0 )
            {
#ifndef FPGA
                media_PlayAudio(AUD_ID_BT_WARNING, 0);
#endif
                open_siri_flag = 1;
                app_hfp_siri_voice(true);
            }
#endif
        }
        break;
#if 0
#ifdef BT_HFP_SUPPORT
        case HFCALL_MACHINE_CURRENT_INCOMMING:
            hfp_handle_key(HFP_KEY_HANGUP_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_OUTGOING:
        break;
        case HFCALL_MACHINE_CURRENT_CALLING:
        {
            uint8_t device_id = app_bt_audio_get_curr_hfp_device();
            struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);
            if(curr_device->switch_sco_to_earbud) {
                //call is active, switch from phone to earphone
                hfp_handle_key(HFP_KEY_ADD_TO_EARPHONE);
            } else {
                //call is active, switch from earphone to phone
                hfp_handle_key(HFP_KEY_CHANGE_TO_PHONE);
            }
        }
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_INCOMMING:
        {
#ifndef FPGA
#ifdef MEDIA_PLAYER_SUPPORT
            audio_player_play_prompt(AUD_ID_BT_WARNING, 0);
#endif
#endif
            hfp_handle_key(HFP_KEY_THREEWAY_HOLD_AND_ANSWER);
        }
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING:
            hfp_handle_key(HFP_KEY_THREEWAY_HANGUP_AND_ANSWER);
        break;
#if BT_DEVICE_NUM > 1
        case HFCALL_MACHINE_CURRENT_IDLE_ANOTHER_IDLE:
        {
                bt_key_handle_customer_volume();
        }
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_HANGUP_CALL);
        break;
        case HFCALL_MACHINE_CURRENT_OUTGOING_ANOTHER_IDLE:
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_IDLE:
        {
            uint8_t device_id = app_bt_audio_get_curr_hfp_device();
            struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);
            if(curr_device->switch_sco_to_earbud) {
                //call is active, switch from phone to earphone
                hfp_handle_key(HFP_KEY_ADD_TO_EARPHONE);
            } else {
                //call is active, switch from earphone to phone
                hfp_handle_key(HFP_KEY_CHANGE_TO_PHONE);
            }
        }
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_INCOMMING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_THREEWAY_HOLD_AND_ANSWER);
        break;
        case HFCALL_MACHINE_CURRENT_3WAY_HOLD_CALLING_ANOTHER_IDLE:
            hfp_handle_key(HFP_KEY_THREEWAY_HANGUP_AND_ANSWER);
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_INCOMMING:
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_OUTGOING:
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_CHANGETOPHONE:
            hfp_handle_key(HFP_KEY_DUAL_HF_CHANGETOPHONE_ANOTHER_ADDTOEARPHONE);
        break;
        case HFCALL_MACHINE_CURRENT_CALLING_ANOTHER_HOLD:
            hfp_handle_key(HFP_KEY_DUAL_HF_HANGUP_CURR_ANSWER_ANOTHER);
        break;
        case HFCALL_MACHINE_CURRENT_INCOMMING_ANOTHER_CALLING:
            hfp_handle_key(HFP_KEY_HANGUP_CALL);
        break;
#endif
#endif /* BT_HFP_SUPPORT */
        default:
        break;
#endif
    }
}

static const bta_key_click_event_cb_t app_key_click_event_cb =
{
    .key_click_func                         = app_key_click_handle_bt_func,
    .key_doubleclick_func                   = app_key_doubleclick_handle_bt_func,
    .key_tripleclick_func                   = app_key_tripleclick_handle_bt_func,
    .key_longpress_func                     = app_key_longpress_handle_bt_func,
};

void app_key_handle_init(void)
{
	BTAPP_TRACE(0,"goc %s", __func__);
    bt_adapter_register_key_evt_handle_cb(&app_key_click_event_cb);
}
#endif
