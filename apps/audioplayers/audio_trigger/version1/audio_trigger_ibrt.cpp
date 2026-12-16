#include <stdio.h>
#include "cmsis_os.h"
#include "bluetooth_bt_api.h"
#include "app_bt_audio.h"
#include "app_utils.h"
#include "app_bt.h"
#include "app_audio.h"
#include "audio_trigger_checker.h"
#include "a2dp_decoder.h"
#include "btapp.h"
#include "bt_drv.h"
#include "bt_drv_reg_op.h"
#include "bt_drv_interface.h"
#include "audio_trigger_common.h"
#include "audio_trigger_a2dp.h"
#include "audioflinger.h"
#include <string.h>

#if defined(BT_SVC_MODULE_IBRT_ENABLED)
#include "app_tws_ibrt_audio_analysis.h"
#include "app_tws_ibrt_audio_sync.h"
#include "audio_trigger_ibrt.h"
#include "app_ibrt_internal.h"
#include "earbud_ux_api.h"
#include "app_tws_profile_sync.h"
#include "app_tws_ibrt_cmd_handler.h"
#include "bts_module_if.h"
#if BLE_AUDIO_ENABLED
#include "app_audio_active_device_manager.h"
#endif

#ifdef A2DP_CP_ACCEL
#define APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME (8)
#else
#define APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME (4)
#endif
#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
#define APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC (0)
#endif

extern uint32_t app_bt_stream_get_dma_buffer_delay_us(void);
extern uint32_t app_bt_stream_get_dma_buffer_samples(void);
extern uint32_t tg_acl_trigger_time;

bool is_need_discards_samples = false;

#define APP_BT_STREAM_MISMATCH_PACKET_THRESHOLD     5

APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T app_bt_stream_ibrt_auto_synchronize_initsync_trigger;

int app_bt_stream_ibrt_auto_synchronize_initsync_dataind_cb(uint8_t device_id, btif_media_header_t * header, unsigned char *buf, unsigned int len)
{
    APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger = &app_bt_stream_ibrt_auto_synchronize_initsync_trigger;
    bool synchronize_ok = false;
    A2DP_AUDIO_LASTFRAME_INFO_T lastframe_info;

    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] dataind_seq:%d/%d timestamp:%d/%d", header->sequenceNumber,
                                                                             sync_trigger->sequenceNumberStart,
                                                                             header->timestamp,
                                                                             sync_trigger->audio_info.timestamp);

    if (a2dp_audio_lastframe_info_get(&lastframe_info)<0){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] force retrigger");
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_DECODE_STATUS_ERROR), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_DECODE_STATUS_ERROR);
        return 0;
    }

    if (app_bt_stream_trigger_stauts_get() != BT_STREAM_TRIGGER_STATUS_WAIT){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] already end");
        a2dp_audio_detect_next_packet_callback_register(NULL);
        a2dp_audio_detect_store_packet_callback_register(NULL);
        return 0;
    }

    if (sync_trigger->sequenceNumberStart < header->sequenceNumber){
#ifdef A2DP_PLAYER_PLAYBACK_WATER_LINE
        A2DP_AUDIO_HEADFRAME_INFO_T headframe_info;
        if (a2dp_audio_decoder_headframe_info_get(&headframe_info) < 0) {
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] force retrigger");
#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_DECODE_STATUS_ERROR), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_DECODE_STATUS_ERROR);
            return 0;
        }
        if (sync_trigger->sequenceNumberStart >= headframe_info.sequenceNumber) {
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] seq:sync_trigger<header");
            synchronize_ok = true;
        } else {
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] do not retrigger");
            synchronize_ok = true;
            //app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SEQ_MISMATCH);
        }
#else
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] force retrigger");
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SEQ_MISMATCH), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SEQ_MISMATCH);
#endif
    }else{
        if (header->sequenceNumber >= sync_trigger->sequenceNumberStart){
            synchronize_ok = true;
        }

        if (synchronize_ok && app_bt_stream_trigger_stauts_get() != BT_STREAM_TRIGGER_STATUS_WAIT){
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] synchronize_failed");
#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_STATUS_ERROR), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_STATUS_ERROR);
            return 0;
        }
#ifdef A2DP_PLAYER_PLAYBACK_WATER_LINE
        //limter to water line upper
        uint32_t list_samples = 0;
        uint32_t limter_water_line_samples = 0;
        limter_water_line_samples = (a2dp_audio_dest_packet_mut_get() * lastframe_info.list_samples);
        a2dp_audio_convert_list_to_samples(&list_samples);
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] synchronize:%d/%d", list_samples, limter_water_line_samples);
        if (list_samples > limter_water_line_samples){
            is_need_discards_samples = true;
            // AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] skip discards:%d", list_samples - limter_water_line_samples);
            // a2dp_audio_discards_samples(list_samples - limter_water_line_samples);
        }
#else
        //flush all
        a2dp_audio_synchronize_dest_packet_mut(0);
#endif
    }

    if (synchronize_ok){
        A2DP_AUDIO_HEADFRAME_INFO_T headframe_info;
        a2dp_audio_decoder_headframe_info_get(&headframe_info);
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC][DATAIND] synchronize_ok :%d", headframe_info.sequenceNumber);
        a2dp_audio_detect_next_packet_callback_register(NULL);
        a2dp_audio_detect_store_packet_callback_register(NULL);
    }else{
        a2dp_audio_detect_first_packet();
    }
    return 0;
}

void app_bt_stream_ibrt_auto_synchronize_initsync_start(uint8_t device_id, APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger)
{
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC] trigger_time:%d seq:%d timestamp:%d SubSeq:%d/%d", sync_trigger->trigger_time,
                                                                                       sync_trigger->audio_info.sequenceNumber,
                                                                                       sync_trigger->audio_info.timestamp,
                                                                                       sync_trigger->audio_info.curSubSequenceNumber,
                                                                                       sync_trigger->audio_info.totalSubSequenceNumber
                                                                                       );
    POSSIBLY_UNUSED struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

    app_bt_stream_ibrt_auto_synchronize_initsync_trigger = *sync_trigger;
    a2dp_audio_detect_next_packet_callback_register(app_bt_stream_ibrt_auto_synchronize_initsync_dataind_cb);
    a2dp_audio_detect_first_packet();
    if (bts_ibrt_if_is_ibrt_link_connected(&curr_device->remote))
    {
        if (sync_trigger->trigger_time > bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote)))
        {
            uint32_t tg_tick = sync_trigger->trigger_time;
            btdrv_syn_clr_trigger(0);
            btdrv_enable_playback_triggler(ACL_TRIGGLE_MODE);
#if BLE_AUDIO_ENABLED
            af_codec_set_device_bt_sync_source(AUD_STREAM_USE_INT_CODEC, AUD_STREAM_PLAYBACK, 0);
#endif
            bt_syn_set_tg_ticks(tg_tick, bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote), BT_TRIG_SLAVE_ROLE,0,false);
            tg_acl_trigger_time = tg_tick;
            app_bt_stream_trigger_stauts_set(BT_STREAM_TRIGGER_STATUS_WAIT);
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC] start slave trigger curr(%d)-->tg(%d)", bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote)), tg_tick);
            app_tws_ibrt_audio_analysis_start(sync_trigger->handler_cnt, AUDIO_ANALYSIS_CHECKER_INTERVEL_INVALID);
            app_tws_ibrt_audio_sync_start();
            app_tws_ibrt_audio_sync_new_reference(sync_trigger->factor_reference);
        }else{
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][INITSYNC] slave failed trigger(%d)-->tg(%d) need resume",
                                                            bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(NULL)),
                                                            sync_trigger->trigger_time);
            app_tws_ibrt_audio_sync_mismatch_resume_notify(device_id);
        }
    }
}

    #define NTT_PROFILE_RECOVERY_CHECK_MS        100
    #define NTT_PROFILE_RECOVERY_MAX_COUNT       10

    static osTimerId ntt_profile_recovery_timer = NULL;

    static uint8_t ntt_profile_recovery_device_id =
        BT_DEVICE_INVALID_ID;

    static uint8_t ntt_profile_recovery_count = 0;

    static bool ntt_profile_recovery_running = false;
    static void ntt_profile_recovery_timer_handler(
        void const *param);

    osTimerDef(
        NTT_PROFILE_RECOVERY_TIMER,
        ntt_profile_recovery_timer_handler);

    static void ntt_profile_recovery_stop(void)
    {
        if (ntt_profile_recovery_timer != NULL)
        {
            osTimerStop(ntt_profile_recovery_timer);
        }

        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY] "
            "stop dev=%d count=%d",
            ntt_profile_recovery_device_id,
            ntt_profile_recovery_count);

        ntt_profile_recovery_device_id =
            BT_DEVICE_INVALID_ID;

        ntt_profile_recovery_count = 0;
        ntt_profile_recovery_running = false;
    }

static void ntt_profile_recovery_timer_handler(void const *param)
{
    POSSIBLY_UNUSED const void *unused_param = param;

    uint8_t device_id;
    struct BT_DEVICE_T *curr_device;

    bool mobile_connected;
    bool profile_exchanged;
    bool a2dp_profile_exchanged;

    if (!ntt_profile_recovery_running)
    {
        return;
    }

#ifdef IBRT
    /*
     * Profile recovery can only be driven by UI Master.
     *
     * If role switch happened while recovery timer was running,
     * stop immediately on Slave.
     */
    uint8_t ui_role = app_ibrt_if_get_ui_role();

    if (ui_role == TWS_UI_SLAVE)
    {
        AUDIOPLAYERS_TRACE(1,"[NTT_PROFILE_RECOVERY] stop on UI slave role=%d",ui_role);
        ntt_profile_recovery_stop();
        return;
    }
#endif

    device_id = ntt_profile_recovery_device_id;

    if (device_id >= BT_DEVICE_NUM)
    {
        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY][ERROR] "
            "invalid dev=%d",
            device_id);

        ntt_profile_recovery_stop();
        return;
    }

    curr_device = app_bt_get_device(device_id);

    if (curr_device == NULL)
    {
        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY][ERROR] "
            "curr_device NULL dev=%d",
            device_id);

        ntt_profile_recovery_stop();
        return;
    }

    mobile_connected =
        bts_bt_if_is_dev_link_connected(
            &curr_device->remote);

    profile_exchanged =
        bts_ibrt_if_is_profile_exchanged(
            &curr_device->remote);

    a2dp_profile_exchanged =
        bts_ibrt_if_a2dp_profile_is_exchanged(
            &curr_device->remote);

    AUDIOPLAYERS_TRACE(
        0,
        "[NTT_PROFILE_RECOVERY] "
        "check dev=%d count=%d "
        "mobile=%d profile=%d a2dp=%d",
        device_id,
        ntt_profile_recovery_count,
        mobile_connected,
        profile_exchanged,
        a2dp_profile_exchanged);

    if (!mobile_connected)
    {
        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY] "
            "mobile disconnected dev=%d",
            device_id);

        ntt_profile_recovery_stop();
        return;
    }

    if (profile_exchanged &&
        a2dp_profile_exchanged)
    {
        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY] "
            "profile ready dev=%d, force retrigger",
            device_id);

        ntt_profile_recovery_stop();

#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_UNKNOW), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(
            RETRIGGER_BY_UNKNOW);

        return;
    }

    if (ntt_profile_recovery_count < 0xFF)
    {
        ntt_profile_recovery_count++;
    }

    if (ntt_profile_recovery_count >=
        NTT_PROFILE_RECOVERY_MAX_COUNT)
    {
        uint8_t fallback_device_id =
            ntt_profile_recovery_device_id;

        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY][TIMEOUT] "
            "dev=%d count=%d "
            "profile=%d a2dp=%d",
            fallback_device_id,
            ntt_profile_recovery_count,
            profile_exchanged,
            a2dp_profile_exchanged);

        ntt_profile_recovery_stop();

#ifdef IBRT
        /*
         * Never force local trigger on Slave.
         * Slave audio must follow IBRT sync from Master.
         */
        if (app_ibrt_middleware_is_ui_slave())
        {
            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_PROFILE_RECOVERY] "
                "skip fallback on UI slave dev=%d",
                fallback_device_id);

            return;
        }
#endif

        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY] "
            "fallback local trigger on master dev=%d",
            fallback_device_id);

        ntt_profile_recovery_local_fallback(
            fallback_device_id);

        return;
    }

    /*
     * Retry on count 1, 4, 8...
     *
     * NTT_PROFILE_RECOVERY_CHECK_MS = 100 ms
     *
     * count 1 -> ~100 ms
     * count 4 -> ~400 ms
     * count 8 -> ~800 ms
     */
    if ((ntt_profile_recovery_count == 1) ||
        ((ntt_profile_recovery_count % 4) == 0))
    {
        bool ibrt_connected =
            bts_ibrt_if_is_ibrt_link_connected(
                &curr_device->remote);

        if (!ibrt_connected)
        {
            bool request_result =
                app_bt_ntt_request_ibrt_link(
                    device_id);

            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_PROFILE_RECOVERY] "
                "IBRT not ready dev=%d request=%d",
                device_id,
                request_result);

            if (ntt_profile_recovery_running &&
                ntt_profile_recovery_timer != NULL)
            {
                osTimerStart(
                    ntt_profile_recovery_timer,
                    NTT_PROFILE_RECOVERY_CHECK_MS);
            }

            return;
        }

        bool recovery_started =
            app_bt_ntt_restart_profile_exchange(
                device_id);

        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_PROFILE_RECOVERY] "
            "retry exchange dev=%d count=%d "
            "result=%d",
            device_id,
            ntt_profile_recovery_count,
            recovery_started);
    }

    if (ntt_profile_recovery_running &&
        ntt_profile_recovery_timer != NULL)
    {
        osTimerStart(
            ntt_profile_recovery_timer,
            NTT_PROFILE_RECOVERY_CHECK_MS);
    }
}

static void ntt_profile_recovery_start(uint8_t device_id)
{
    if (device_id >= BT_DEVICE_NUM)
    {
        AUDIOPLAYERS_TRACE(0,"[NTT_PROFILE_RECOVERY][ERROR] start invalid dev=%d",device_id);
        return;
    }

#ifdef IBRT
    /*
     * Only UI Master is allowed to drive IBRT/profile recovery.
     *
     * Slave must wait for Master profile/audio synchronization.
     */
    uint8_t ui_role = app_ibrt_if_get_ui_role();

    if (ui_role == TWS_UI_SLAVE)
    {
        AUDIOPLAYERS_TRACE(0,"[NTT_PROFILE_RECOVERY] skip start on UI slave dev=%d",device_id);
        return;
    }
#endif

    if (!bts_tws_if_is_tws_link_connected())
    {
        AUDIOPLAYERS_TRACE(0,"[NTT_PROFILE_RECOVERY] skip start: TWS disconnected dev=%d",device_id);
        return;
    }

    if (ntt_profile_recovery_timer == NULL)
    {
        ntt_profile_recovery_timer = osTimerCreate(osTimer(NTT_PROFILE_RECOVERY_TIMER),osTimerOnce,NULL);

        if (ntt_profile_recovery_timer == NULL)
        {
            AUDIOPLAYERS_TRACE(0,"[NTT_PROFILE_RECOVERY][ERROR] create timer failed");
            return;
        }
    }

    /*
     * Same mobile is already under recovery.
     */
    if (ntt_profile_recovery_running && ntt_profile_recovery_device_id == device_id)
    {
        AUDIOPLAYERS_TRACE(0,"[NTT_PROFILE_RECOVERY] already running dev=%d count=%d",device_id,ntt_profile_recovery_count);
        return;
    }

    if (ntt_profile_recovery_timer != NULL)
    {
        osTimerStop(ntt_profile_recovery_timer);
    }

    ntt_profile_recovery_device_id = device_id;
    ntt_profile_recovery_count = 0;
    ntt_profile_recovery_running = true;

    AUDIOPLAYERS_TRACE(0,"[NTT_PROFILE_RECOVERY] start master dev=%d",device_id);
    osTimerStart(ntt_profile_recovery_timer,10);
}


/*
* 等待第二支手機 Profile Exchange 完成的 packet 次數。
*
* 目的：
* Profile 尚未交換完成時，不要立即啟動 Master local trigger，
* 避免 Slave 收不到 APP_TWS_CMD_SET_TRIGGER_TIME 而無聲。
*
* 若等待超時，仍保留原本 local trigger fallback，
* 避免 Master 也永久無聲。
*/
#define NTT_PROFILE_EXCHANGE_WAIT_MAX_PACKETS    400
static uint16_t ntt_profile_exchange_wait_count[BT_DEVICE_NUM] = {0};
/* Test R7: throttle packet-path diagnostic traces, not Bluetooth behavior. */
static uint32_t ntt_trigger_diag_packet_count[BT_DEVICE_NUM] = {0};

int app_bt_stream_ibrt_audio_master_detect_next_packet_cb(
    uint8_t device_id,
    btif_media_header_t *header,
    unsigned char *buf,
    unsigned int len)
{
#ifdef A2DP_PLAYER_PLAYBACK_WATER_LINE
    A2DP_AUDIO_SYNCFRAME_INFO_T sync_info;
    A2DP_AUDIO_HEADFRAME_INFO_T headframe_info;
#endif

#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
    uint8_t codec_type =
        bta_get_curr_a2dp_codec_type();
#endif

    /*
     * 目前 callback 沒有直接使用這些參數。
     * 避免某些編譯設定產生 unused parameter warning。
     */
    POSSIBLY_UNUSED btif_media_header_t *unused_header =
        header;

    POSSIBLY_UNUSED unsigned char *unused_buf =
        buf;

    POSSIBLY_UNUSED unsigned int unused_len =
        len;

    if (app_bt_stream_trigger_stauts_get() ==
        BT_STREAM_TRIGGER_STATUS_INIT)
    {
        ibrt_ctrl_t *p_ibrt_ctrl = NULL;
        struct BT_DEVICE_T *curr_device = NULL;

        int32_t dma_buffer_samples =
            app_bt_stream_get_dma_buffer_samples() / 2;

        /*
         * 必須先檢查 device_id，
         * 再呼叫 app_bt_get_device()。
         */
        if (device_id >= BT_DEVICE_NUM)
        {
            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER][ERROR] "
                "invalid device_id=%d max=%d",
                device_id,
                BT_DEVICE_NUM);

            goto exit;
        }

        curr_device =
            app_bt_get_device(device_id);

        if (curr_device == NULL)
        {
            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER][ERROR] "
                "curr_device NULL dev=%d",
                device_id);

            ntt_profile_exchange_wait_count[device_id] = 0;

            goto exit;
        }

        p_ibrt_ctrl =
            app_tws_ibrt_get_bt_ctrl_ctx();

        if (p_ibrt_ctrl == NULL)
        {
            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER][ERROR] "
                "ibrt ctrl NULL dev=%d",
                device_id);

            goto exit;
        }

        /*
         * 將所有條件先讀取一次。
         *
         * 避免同一個 callback 裡重複呼叫 API 時，
         * 因非同步狀態更新而得到不同結果。
         */
        bool ibrt_link_connected =
            bts_ibrt_if_is_ibrt_link_connected(
                &curr_device->remote);

        bool mobile_link_connected =
            bts_bt_if_is_dev_link_connected(
                &curr_device->remote);

        bool profile_exchanged =
            bts_ibrt_if_is_profile_exchanged(
                &curr_device->remote);

        bool a2dp_profile_exchanged =
            bts_ibrt_if_a2dp_profile_is_exchanged(
                &curr_device->remote);

        bool start_ibrt_onprocess =
            app_ibrt_if_start_ibrt_onprocess(
                &curr_device->remote);

        bool sync_a2dp_onprocess =
            app_ibrt_sync_a2dp_status_onprocess(
                &curr_device->remote);

        uint8_t mobile_link_mode =
            bts_bt_if_get_dev_link_mode(
                &curr_device->remote);

        /* Print only one out of 256 callbacks per device to avoid UART flooding. */
        const bool ntt_trigger_diag_print =
            ((ntt_trigger_diag_packet_count[device_id]++ & 0xFFU) == 0U);
        if (ntt_trigger_diag_print)
        AUDIOPLAYERS_TRACE(
            0,
            "[NTT_DUAL_PHONE_TRIGGER] "
            "dev=%d profile=%d a2dp_profile=%d "
            "start_ibrt=%d sync_a2dp=%d "
            "mobile_link=%d ibrt_link=%d "
            "link_mode=%d wait=%d status=%d",
            device_id,
            profile_exchanged,
            a2dp_profile_exchanged,
            start_ibrt_onprocess,
            sync_a2dp_onprocess,
            mobile_link_connected,
            ibrt_link_connected,
            mobile_link_mode,
            ntt_profile_exchange_wait_count[device_id],
            app_bt_stream_trigger_stauts_get());

        /*
         * 目前 mobile link 被判定為 IBRT link，
         * 代表角色或 link context 不一致。
         */
        if (ibrt_link_connected)
        {
            ntt_profile_exchange_wait_count[device_id] = 0;

            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER] "
                "branch=ROLE_MISMATCH "
                "dev=%d mobile_link=%d",
                device_id,
                mobile_link_connected);

#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_ROLE_MISMATCH), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(
                RETRIGGER_BY_ROLE_MISMATCH);
        }

        /*
        * NTT:
        *
        * Single-ear standalone playback.
        *
        * When peer TWS disappears but this ear already owns a valid
        * mobile ACL, IBRT Profile Exchange is no longer required.
        *
        * Do NOT enter:
        *   WAIT_PROFILE_RECOVERY
        *   WAIT_IBRT_PROCESS
        *   TWS_INITIAL_SYNC
        *
        * Start local A2DP trigger directly.
        */
        else if (!bts_tws_if_is_tws_link_connected() && mobile_link_connected)
        {
            ntt_profile_exchange_wait_count[device_id] = 0;

            /*
            * Stop any stale recovery timer/state left from the
            * previous TWS session.
            */
            ntt_profile_recovery_stop();

            AUDIOPLAYERS_TRACE(0,"[NTT_DUAL_PHONE_TRIGGER] branch=STANDALONE_LOCAL dev=%d mobile=%d profile=%d a2dp_profile=%d start_ibrt=%d sync_a2dp=%d",
                device_id,
                mobile_link_connected,
                profile_exchanged,
                a2dp_profile_exchanged,
                start_ibrt_onprocess,
                sync_a2dp_onprocess);

            /*
            * Existing NTT local fallback path.
            *
            * This starts playback locally without waiting for
            * TWS/Profile Exchange.
            */
            ntt_profile_recovery_local_fallback(device_id);
            return 0;
        }

        /*
         * Profile Exchange 尚未完成。
         *
         * 不再先啟動 Master local trigger。
         *
         * 舊流程會造成：
         *
         * Master 先播放約 0.3～0.6 秒
         *      ↓
         * Profile Ready
         *      ↓
         * force retrigger 關閉 Master Player
         *      ↓
         * 雙耳重新同步播放
         *
         * 新流程改為：
         *
         * 先等待 IBRT/Profile Recovery
         *      ↓
         * Profile Ready
         *      ↓
         * force retrigger
         *      ↓
         * 直接進入 TWS_INITIAL_SYNC
         *      ↓
         * 雙耳同時播放
         */
        else if (!profile_exchanged &&
                 !start_ibrt_onprocess &&
                 !sync_a2dp_onprocess)
        {
            if (ntt_trigger_diag_print)
            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER] "
                "branch=WAIT_PROFILE_RECOVERY "
                "dev=%d profile=%d a2dp=%d "
                "mobile=%d ibrt=%d",
                device_id,
                profile_exchanged,
                a2dp_profile_exchanged,
                mobile_link_connected,
                ibrt_link_connected);

            /*
             * 啟動 application recovery。
             *
             * Recovery 會依序：
             * 1. 確認／建立手機 IBRT link；
             * 2. 執行 Profile Exchange；
             * 3. Profile Ready 後 force retrigger；
             * 4. 重新進入本函數的 TWS_INITIAL_SYNC。
             */
            ntt_profile_recovery_start(device_id);

            /*
             * 不註銷 packet callback，
             * 也不呼叫 app_bt_stream_trigger_start()。
             *
             * 清除目前 cached packet，
             * 回到 first-packet detect 狀態。
             */
            a2dp_audio_synchronize_dest_packet_mut(0);
            a2dp_audio_detect_first_packet();

            return 0;
        }
        /*
         * IBRT Profile Exchange 或 A2DP status sync 正在處理，
         * 或 A2DP Profile 尚未交換完成。
         *
         * 保留 callback，等待下一個 packet 再檢查。
         */
        else if (start_ibrt_onprocess ||
                 sync_a2dp_onprocess ||
                 !a2dp_profile_exchanged
#if BLE_AUDIO_ENABLED
                 ||
                 (app_audio_adm_get_le_audio_music_stream_device() !=
                  BT_DEVICE_INVALID_ID)
#endif
                 )
        {
            ntt_profile_exchange_wait_count[device_id] = 0;

            a2dp_audio_synchronize_dest_packet_mut(0);
            a2dp_audio_detect_first_packet();

            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER] "
                "branch=WAIT_IBRT_PROCESS "
                "dev=%d start_ibrt=%d "
                "sync_a2dp=%d "
                "profile=%d a2dp_profile=%d",
                device_id,
                start_ibrt_onprocess,
                sync_a2dp_onprocess,
                profile_exchanged,
                a2dp_profile_exchanged);

            return 0;
        }
        /*
         * Profile Exchange 已完成。
         * 執行正常的 Master/Slave Initial Sync。
         */
        else
        {
            ntt_profile_exchange_wait_count[device_id] = 0;

            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER] "
                "branch=TWS_INITIAL_SYNC dev=%d",
                device_id);

            if ((p_ibrt_ctrl->tws_mode ==
                 IBRT_SNIFF_MODE) ||
                (mobile_link_mode ==
                 IBRT_SNIFF_MODE))
            {
                a2dp_audio_synchronize_dest_packet_mut(0);
                a2dp_audio_detect_first_packet();

                AUDIOPLAYERS_TRACE(
                    0,
                    "[AUTO_SYNC][MASTER] "
                    "cache skip delay dma trigger2");

                return 0;
            }

#ifdef A2DP_PLAYER_PLAYBACK_WATER_LINE
            uint32_t dest_waterline_samples = 0;
            uint32_t list_samples = 0;

            dest_waterline_samples =
                app_bt_stream_get_dma_buffer_samples() /
                2 *
                A2DP_PLAYER_PLAYBACK_WATER_LINE;

            a2dp_audio_convert_list_to_samples(
                &list_samples);

            if (list_samples < dest_waterline_samples)
            {
                a2dp_audio_detect_first_packet();

                AUDIOPLAYERS_TRACE(
                    0,
                    "[AUTO_SYNC][MASTER] "
                    "cache skip fill data sample:%d",
                    list_samples);

                return 0;
            }

            a2dp_audio_decoder_headframe_info_get(
                &headframe_info);

#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            if (codec_type ==
                BT_A2DP_CODEC_TYPE_LHDC)
            {
                sync_info.sequenceNumber =
                    headframe_info.sequenceNumber;
            }
            else
#endif
            {
                sync_info.sequenceNumber =
                    headframe_info.sequenceNumber + 1;
            }

            a2dp_audio_synchronize_packet(
                &sync_info,
                A2DP_AUDIO_SYNCFRAME_MASK_SEQ);
#else
            a2dp_audio_synchronize_dest_packet_mut(0);
#endif

            AUDIOPLAYERS_TRACE(
                0,
                "[AUTO_SYNC][MASTER] "
                "cache ok use dma trigger2");

#ifdef A2DP_CP_ACCEL
#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            if (codec_type ==
                BT_A2DP_CODEC_TYPE_LHDC)
            {
                app_bt_stream_trigger_start(
                    device_id,
                    APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC -
                        a2dp_audio_frame_delay_get());
            }
            else
#endif
            {
                app_bt_stream_trigger_start(
                    device_id,
                    APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME -
                        a2dp_audio_frame_delay_get());
            }
#else
            app_bt_stream_trigger_start(
                device_id,
                APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME);
#endif

            APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T sync_trigger;
            A2DP_AUDIO_HEADFRAME_INFO_T
                trigger_headframe_info;
            A2DP_AUDIO_LASTFRAME_INFO_T
                lastframe_info;

            memset(
                &sync_trigger,
                0,
                sizeof(
                    APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T));

            memset(
                &trigger_headframe_info,
                0,
                sizeof(
                    A2DP_AUDIO_HEADFRAME_INFO_T));

            memset(
                &lastframe_info,
                0,
                sizeof(
                    A2DP_AUDIO_LASTFRAME_INFO_T));

            sync_trigger.trigger_time =
                tg_acl_trigger_time;

#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            if (codec_type ==
                BT_A2DP_CODEC_TYPE_LHDC)
            {
                sync_trigger.trigger_skip_frame =
                    APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC -
                    a2dp_audio_frame_delay_get();
            }
            else
#endif
            {
                sync_trigger.trigger_skip_frame =
                    APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME -
                    a2dp_audio_frame_delay_get();
            }

            sync_trigger.trigger_type =
                APP_TWS_IBRT_AUDIO_TRIGGER_TYPE_INIT_SYNC;

            if (a2dp_audio_lastframe_info_get(
                    &lastframe_info) < 0)
            {
                AUDIOPLAYERS_TRACE(
                    0,
                    "[NTT_DUAL_PHONE_TRIGGER][ERROR] "
                    "lastframe info failed dev=%d",
                    device_id);

                goto exit;
            }

            a2dp_audio_decoder_headframe_info_get(
                &trigger_headframe_info);

            sync_trigger.sequenceNumberStart =
                trigger_headframe_info.sequenceNumber;

            AUDIOPLAYERS_TRACE(
                0,
                "[NTT_DUAL_PHONE_TRIGGER] "
                "dev=%d sequenceNumberStart=%d",
                device_id,
                sync_trigger.sequenceNumberStart);

#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            if (codec_type ==
                BT_A2DP_CODEC_TYPE_LHDC)
            {
                sync_trigger.audio_info.sequenceNumber =
                    lastframe_info.sequenceNumber +
                    APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC;

                if (lastframe_info.totalSubSequenceNumber)
                {
                    sync_trigger.audio_info.timestamp =
                        lastframe_info.timestamp +
                        (lastframe_info.totalSubSequenceNumber *
                         lastframe_info.frame_samples) *
                            APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC;
                }
                else
                {
                    sync_trigger.audio_info.timestamp =
                        lastframe_info.timestamp +
                        dma_buffer_samples *
                            APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC;
                }
            }
            else
#endif
            {
                sync_trigger.audio_info.sequenceNumber =
                    lastframe_info.sequenceNumber +
                    APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME;

                if (lastframe_info.totalSubSequenceNumber)
                {
                    sync_trigger.audio_info.timestamp =
                        lastframe_info.timestamp +
                        (lastframe_info.totalSubSequenceNumber *
                         lastframe_info.frame_samples) *
                            APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME;
                }
                else
                {
                    sync_trigger.audio_info.timestamp =
                        lastframe_info.timestamp +
                        dma_buffer_samples *
                            APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME;
                }
            }

            sync_trigger.audio_info.curSubSequenceNumber =
                lastframe_info.curSubSequenceNumber;

            sync_trigger.audio_info.totalSubSequenceNumber =
                lastframe_info.totalSubSequenceNumber;

            sync_trigger.audio_info.frame_samples =
                lastframe_info.frame_samples;

            sync_trigger.factor_reference =
                a2dp_audio_get_output_config()->
                    factor_reference;

            sync_trigger.a2dp_session =
                bta_tws_a2dp_get_ibrt_session(
                    device_id);

            sync_trigger.handler_cnt = 0;

#if defined(IBRT_UI)
            sync_trigger.mobile_addr =
                curr_device->remote;
#endif

            /*
             * Master 自己建立 Initial Sync。
             */
            app_bt_stream_ibrt_auto_synchronize_initsync_start(
                device_id,
                &sync_trigger);

            /*
             * 傳送 Trigger 前再次確認狀態。
             */
            bool send_mobile_link_connected =
                bts_bt_if_is_dev_link_connected(
                    &curr_device->remote);

            bool send_profile_exchanged =
                bts_ibrt_if_is_profile_exchanged(
                    &curr_device->remote);

            if (send_mobile_link_connected &&
                send_profile_exchanged)
            {
                AUDIOPLAYERS_TRACE(
                    0,
                    "[NTT_DUAL_PHONE_TRIGGER] "
                    "send SET_TRIGGER_TIME "
                    "dev=%d session=%d "
                    "trigger_time=%u",
                    device_id,
                    sync_trigger.a2dp_session,
                    sync_trigger.trigger_time);

                AUDIOPLAYERS_TRACE(0,
                    "[NTT_A2DP_SYNC] MASTER_SEND_TRIGGER dev=%d session=%d tick=%u",
                    device_id, sync_trigger.a2dp_session,
                    (unsigned int)sync_trigger.trigger_time);
                tws_ctrl_send_cmd(
                    APP_TWS_CMD_SET_TRIGGER_TIME,
                    (uint8_t *)&sync_trigger,
                    sizeof(
                        APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T));
            }
            else
            {
                AUDIOPLAYERS_TRACE(
                    0,
                    "[NTT_DUAL_PHONE_TRIGGER][ERROR] "
                    "skip SET_TRIGGER_TIME "
                    "dev=%d mobile_link=%d "
                    "profile=%d",
                    device_id,
                    send_mobile_link_connected,
                    send_profile_exchanged);
            }
        }
    }
    else
    {
        if (app_bt_stream_trigger_stauts_get() ==
            BT_STREAM_TRIGGER_STATUS_NULL)
        {
            AUDIOPLAYERS_TRACE(
                0,
                "[AUTO_SYNC][MASTER] "
                "audio not ready skip it");
        }
        else
        {
            AUDIOPLAYERS_TRACE(
                0,
                "[AUTO_SYNC][MASTER] "
                "unhandle status:%d",
                app_bt_stream_trigger_stauts_get());

#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_UNKNOW), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(
                RETRIGGER_BY_UNKNOW);
        }
    }

exit:
    return 0;
}

int app_bt_stream_ibrt_audio_master_detect_next_packet_start(void)
{
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][MASTER] start");

    a2dp_audio_detect_next_packet_callback_register(app_bt_stream_ibrt_audio_master_detect_next_packet_cb);
    return 0;
}

#define SLAVE_DETECT_NEXT_PACKET_TO_RETRIGGER_THRESHOLD (120)
static uint32_t slave_detect_next_packet_cnt = 0;
int app_bt_stream_ibrt_audio_slave_detect_next_packet_waitforever_cb(uint8_t device_id, btif_media_header_t * header, unsigned char *buf, unsigned int len)
{
    POSSIBLY_UNUSED struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);
    if (bts_bt_if_is_dev_link_connected(&curr_device->remote) || ++slave_detect_next_packet_cnt > SLAVE_DETECT_NEXT_PACKET_TO_RETRIGGER_THRESHOLD){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][SLAVE] detect_next_packet ok but is_ibrt_master_connected:%d mismatch packet_cnt:%d\n", bts_bt_if_is_dev_link_connected(&curr_device->remote),
                                                                                slave_detect_next_packet_cnt);
        slave_detect_next_packet_cnt = 0;
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_ROLE_MISMATCH), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_ROLE_MISMATCH);
    }else{
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][SLAVE] detect_next_packet cnt:%d\n", slave_detect_next_packet_cnt);
        a2dp_audio_detect_first_packet();
    }
    return 0;
}

int app_bt_stream_ibrt_audio_slave_detect_next_packet_cb(uint8_t device_id, btif_media_header_t * header, unsigned char *buf, unsigned int len)
{
    if(app_bt_stream_trigger_onprocess()){
        ibrt_ctrl_t  *p_ibrt_ctrl = app_tws_ibrt_get_bt_ctrl_ctx();
        int32_t dma_buffer_samples = app_bt_stream_get_dma_buffer_samples()/2;
        POSSIBLY_UNUSED struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

        if (bts_bt_if_is_dev_link_connected(&curr_device->remote))
        {
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][SLAVE] cache ok but is_ibrt_master_connected:%d mismatch\n", bts_bt_if_is_dev_link_connected(&curr_device->remote));
#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_ROLE_MISMATCH), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_ROLE_MISMATCH);
        }
        else
        {
            if (bts_ibrt_if_is_ibrt_link_connected(&curr_device->remote) &&
                (p_ibrt_ctrl->tws_mode == IBRT_SNIFF_MODE    ||
                 bts_bt_if_get_dev_link_mode(&curr_device->remote) == IBRT_SNIFF_MODE ||
                !bts_ibrt_if_is_profile_exchanged(&curr_device->remote)))
            {
                //flush all
                a2dp_audio_synchronize_dest_packet_mut(0);
                a2dp_audio_detect_first_packet();
                AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][SLAVE]cache skip delay dma trigger2\n");
                return 0;
            }
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][SLAVE]cache ok use dma trigger2\n");
            // NTT A2DP sync test: diagnostic only. This is the slave trigger
            // preparation point, NOT proof that PCM playback is already ready.
            // Do not gate the native trigger or Connected Prompt here.
            AUDIOPLAYERS_TRACE(0, "[NTT_A2DP_SYNC] SLAVE_TRIGGER_PREPARED dev=%d", device_id);
            //flush all
            a2dp_audio_synchronize_dest_packet_mut(0);
#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            uint8_t codec_type = bta_get_curr_a2dp_codec_type();
#endif
#ifdef A2DP_CP_ACCEL
#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            if(codec_type == BT_A2DP_CODEC_TYPE_LHDC)
            {
                app_bt_stream_trigger_start(device_id, APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC - a2dp_audio_frame_delay_get());
            }
            else
#endif
            {
                app_bt_stream_trigger_start(device_id, APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME - a2dp_audio_frame_delay_get());
            }
#else
            app_bt_stream_trigger_start(device_id, APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME);
#endif
            APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T sync_trigger = {0,};
            A2DP_AUDIO_LASTFRAME_INFO_T lastframe_info = {0,};
            sync_trigger.trigger_time = tg_acl_trigger_time;
#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            if(codec_type == BT_A2DP_CODEC_TYPE_LHDC)
            {
                sync_trigger.trigger_skip_frame = APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC - a2dp_audio_frame_delay_get();
            }
            else
#endif
            {
                sync_trigger.trigger_skip_frame = APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME - a2dp_audio_frame_delay_get();
            }
            sync_trigger.trigger_type = APP_TWS_IBRT_AUDIO_TRIGGER_TYPE_INIT_SYNC;
            if (a2dp_audio_lastframe_info_get(&lastframe_info)<0){
                goto exit;
            }
#if defined(A2DP_LHDC_ON) || defined(A2DP_LHDCV5_ON)
            if(codec_type == BT_A2DP_CODEC_TYPE_LHDC)
            {
                sync_trigger.audio_info.sequenceNumber = lastframe_info.sequenceNumber + APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC;
                sync_trigger.audio_info.timestamp = lastframe_info.timestamp + dma_buffer_samples * APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME_LHDC;
            }
            else
#endif
            {
                sync_trigger.audio_info.sequenceNumber = lastframe_info.sequenceNumber + APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME;
                sync_trigger.audio_info.timestamp = lastframe_info.timestamp + dma_buffer_samples * APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_INITSYNC_SKIP_FRAME;
            }
            sync_trigger.audio_info.curSubSequenceNumber = lastframe_info.curSubSequenceNumber;
            sync_trigger.audio_info.totalSubSequenceNumber = lastframe_info.totalSubSequenceNumber;
            sync_trigger.audio_info.frame_samples = lastframe_info.frame_samples;
            sync_trigger.factor_reference = a2dp_audio_get_output_config() ? a2dp_audio_get_output_config()->factor_reference : 1.0f;
            sync_trigger.a2dp_session = bta_tws_a2dp_get_ibrt_session(device_id);
            sync_trigger.handler_cnt = 0;

            app_bt_stream_ibrt_auto_synchronize_initsync_start(device_id, &sync_trigger);
        }
    }
exit:
    return 0;
}

int app_bt_stream_ibrt_audio_slave_detect_next_packet_start(int need_autotrigger)
{
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][SLAVE] start");
    slave_detect_next_packet_cnt = 0;
    if (need_autotrigger){
        a2dp_audio_detect_next_packet_callback_register(app_bt_stream_ibrt_audio_slave_detect_next_packet_waitforever_cb);
    }else{
        app_tws_ibrt_audio_analysis_start(0, AUDIO_ANALYSIS_CHECKER_INTERVEL_INVALID);
        app_tws_ibrt_audio_sync_start();
        a2dp_audio_detect_next_packet_callback_register(app_bt_stream_ibrt_audio_slave_detect_next_packet_cb);
    }
    return 0;
}


typedef enum {
    APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_IDLE,
    APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_ONPROCESS,
    APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_SYNCOK,
}APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_TYPE;

#define APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_CNT_LIMIT (100)
void app_bt_stream_ibrt_set_trigger_time(uint8_t device_id, APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger);
void app_bt_stream_ibrt_auto_synchronize_initsync_start(uint8_t device_id, APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger);
static APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T app_bt_stream_ibrt_auto_synchronize_trigger;
static uint32_t app_bt_stream_ibrt_auto_synchronize_cnt = 0;
int app_bt_stream_ibrt_audio_mismatch_stopaudio(uint8_t device_id);
void app_bt_stream_ibrt_auto_synchronize_hungup(void);
void app_bt_stream_ibrt_auto_synchronize_stop(void);
static APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_TYPE ibrt_auto_synchronize_status = APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_IDLE;

int app_bt_stream_ibrt_auto_synchronize_status_set(APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_TYPE status)
{
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC] status set:%d", status);
    ibrt_auto_synchronize_status = status;
    return 0;
}

// Quiet status probe for A2DP PCM callback: never print from the audio thread.
extern "C" bool ntt_a2dp_slave_native_sync_ready(void)
{
    return ibrt_auto_synchronize_status == APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_SYNCOK;
}

APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_TYPE app_bt_stream_ibrt_auto_synchronize_status_get(void)
{
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC] get status:%d", ibrt_auto_synchronize_status);
    return ibrt_auto_synchronize_status;
}

int app_bt_stream_ibrt_auto_synchronize_trigger_start(uint8_t device_id, btif_media_header_t * header, unsigned char *buf, unsigned int len)
{
    APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger = &app_bt_stream_ibrt_auto_synchronize_trigger;
    struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

    app_bt_stream_ibrt_auto_synchronize_stop();
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC] trigger:%d Seq:%d timestamp:%d SubSeq:%d/%d currSeq:%d",
                                                                                   sync_trigger->trigger_time,
                                                                                   sync_trigger->audio_info.sequenceNumber,
                                                                                   sync_trigger->audio_info.timestamp,
                                                                                   sync_trigger->audio_info.curSubSequenceNumber,
                                                                                   sync_trigger->audio_info.totalSubSequenceNumber,
                                                                                   header->sequenceNumber
                                                                                   );

    if (bts_ibrt_if_is_ibrt_link_connected(&curr_device->remote)){
        if (sync_trigger->trigger_time >= bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote))){
            app_bt_stream_ibrt_set_trigger_time(device_id, sync_trigger);
        }else{
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC]failed trigger(%d)-->tg(%d) need resume",
                    bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote)),
                    sync_trigger->trigger_time);

#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_TRIGGER_FAIL), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_TRIGGER_FAIL);
            //app_tws_ibrt_audio_sync_mismatch_resume_notify(device_id);
        }
    }else{
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC] ok but is_ibrt_master_connected:%d mismatch\n", bts_bt_if_is_dev_link_connected(&curr_device->remote));
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_ROLE_MISMATCH), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_ROLE_MISMATCH);
    }

    return 0;
}

int app_bt_stream_ibrt_auto_synchronize_dataind_cb(uint8_t device_id, btif_media_header_t * header, unsigned char *buf, unsigned int len)
{
    APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger = &app_bt_stream_ibrt_auto_synchronize_trigger;
    bool synchronize_ok = false;
    int32_t timestamp_diff = 0;
    int32_t dma_buffer_samples = 0;
    int32_t frame_totle_samples = 0;
    POSSIBLY_UNUSED struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

    frame_totle_samples = sync_trigger->audio_info.totalSubSequenceNumber * sync_trigger->audio_info.frame_samples;
    timestamp_diff = sync_trigger->audio_info.timestamp - header->timestamp;

    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] seq:%d/%d timestamp:%d/%d cnt:%d", header->sequenceNumber,
                                                                                    sync_trigger->audio_info.sequenceNumber,
                                                                                    header->timestamp,
                                                                                    sync_trigger->audio_info.timestamp,
                                                                                    app_bt_stream_ibrt_auto_synchronize_cnt);

    if (++app_bt_stream_ibrt_auto_synchronize_cnt > APP_BT_STREAM_IBRT_AUTO_SYNCHRONIZE_CNT_LIMIT){
        app_bt_stream_ibrt_auto_synchronize_stop();
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] SYNCHRONIZE_CNT_LIMIT, we need force retrigger");
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SYNCHRONIZE_CNT_LIMIT), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SYNCHRONIZE_CNT_LIMIT);
    }else if (bts_bt_if_is_dev_link_connected(&curr_device->remote)){
        app_bt_stream_ibrt_auto_synchronize_stop();
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] find role to master, we need force retrigger");
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_ROLE_MISMATCH), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_ROLE_MISMATCH);
    }else if (sync_trigger->audio_info.sequenceNumber < header->sequenceNumber){
        app_bt_stream_ibrt_auto_synchronize_stop();
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] seq timestamp:%d/%d mismatch need resume", header->timestamp,
                                                                                               sync_trigger->audio_info.timestamp);
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SEQ_MISMATCH), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SEQ_MISMATCH);
    }else{
        if (header->sequenceNumber >= sync_trigger->audio_info.sequenceNumber &&
            !sync_trigger->audio_info.totalSubSequenceNumber){
            synchronize_ok = true;
        }else if (header->timestamp == sync_trigger->audio_info.timestamp){
            synchronize_ok = true;
        }

        dma_buffer_samples = app_bt_stream_get_dma_buffer_samples()/2;

        if (sync_trigger->audio_info.timestamp >= header->timestamp && sync_trigger->audio_info.totalSubSequenceNumber){
            if (timestamp_diff < dma_buffer_samples){
                AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] timestamp_diff < dma_buffer_samples synchronize ok");
                synchronize_ok = true;
            }else if (timestamp_diff < frame_totle_samples){
                AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] timestamp_diff < frame_totle_samples synchronize ok");
                synchronize_ok = true;
            }
        }

        if (!synchronize_ok && header->sequenceNumber >= sync_trigger->audio_info.sequenceNumber){

            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] timestamp %d vs %d", sync_trigger->audio_info.timestamp - header->timestamp,
                                                                      frame_totle_samples);
            if ((sync_trigger->audio_info.timestamp - header->timestamp) <= (uint32_t)(frame_totle_samples*3)){
                sync_trigger->audio_info.sequenceNumber++;
                AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] timestamp try sequenceNumber:%d", header->sequenceNumber);
            }
        }

        //flush all
        a2dp_audio_synchronize_dest_packet_mut(0);

        if (synchronize_ok){
            A2DP_AUDIO_LASTFRAME_INFO_T lastframe_info;
            if (a2dp_audio_lastframe_info_get(&lastframe_info) < 0){
                AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND]synchronize ok but lastframe error");
                goto exit;
            }

            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND]synchronize ok timestamp_diff:%d frame_samples:%d", timestamp_diff,
                                                                                                    lastframe_info.frame_samples);
            sync_trigger->trigger_type = APP_TWS_IBRT_AUDIO_TRIGGER_TYPE_LOCAL;
            sync_trigger->audio_info.sequenceNumber = header->sequenceNumber;
            sync_trigger->audio_info.timestamp = header->timestamp;
            if (sync_trigger->audio_info.totalSubSequenceNumber){
                sync_trigger->audio_info.curSubSequenceNumber = timestamp_diff/lastframe_info.frame_samples;
                AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND]synchronize ok tstmp_diff:%d/%d SubSeq:%d", timestamp_diff, sync_trigger->audio_info.frame_samples,
                                                                                           sync_trigger->audio_info.curSubSequenceNumber);
            }else{
                sync_trigger->audio_info.curSubSequenceNumber = 0;
            }
            sync_trigger->audio_info.totalSubSequenceNumber = lastframe_info.totalSubSequenceNumber;
            sync_trigger->audio_info.frame_samples = lastframe_info.frame_samples;
            if (sync_trigger->audio_info.totalSubSequenceNumber &&
                sync_trigger->audio_info.curSubSequenceNumber >= sync_trigger->audio_info.totalSubSequenceNumber){
                AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND]synchronize ok but sbc & timestamp is ms so force trigger");
                app_bt_stream_ibrt_auto_synchronize_stop();
#if !defined(BQB_PTS_TEST)
                AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SEQ_MISMATCH), __func__, (unsigned)__LINE__);
#endif
                app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SEQ_MISMATCH);
            }else{
                a2dp_audio_detect_store_packet_callback_register(app_bt_stream_ibrt_auto_synchronize_trigger_start);
            }
        }else{
            a2dp_audio_detect_first_packet();
        }
    }
exit:
    return 0;
}

void app_bt_stream_ibrt_auto_synchronize_start(APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger)
{
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNC][DATAIND] trigger_time:%d seq:%d timestamp:%d SubSeq:%d/%d", sync_trigger->trigger_time,
                                                                                       sync_trigger->audio_info.sequenceNumber,
                                                                                       sync_trigger->audio_info.timestamp,
                                                                                       sync_trigger->audio_info.curSubSequenceNumber,
                                                                                       sync_trigger->audio_info.totalSubSequenceNumber
                                                                                       );
    app_bt_stream_ibrt_auto_synchronize_status_set(APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_ONPROCESS);
    app_bt_stream_ibrt_auto_synchronize_cnt = 0;
    app_bt_stream_ibrt_auto_synchronize_trigger = *sync_trigger;
    a2dp_audio_detect_next_packet_callback_register(app_bt_stream_ibrt_auto_synchronize_dataind_cb);
    a2dp_audio_detect_first_packet();
}


void app_bt_stream_ibrt_auto_synchronize_hungup(void)
{
    a2dp_audio_detect_next_packet_callback_register(NULL);
    a2dp_audio_detect_store_packet_callback_register(NULL);
}

void app_bt_stream_ibrt_auto_synchronize_stop(void)
{
    app_bt_stream_ibrt_auto_synchronize_hungup();
    app_bt_stream_ibrt_auto_synchronize_cnt = 0;
    app_bt_stream_ibrt_auto_synchronize_status_set(APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_IDLE);
}

void app_bt_stream_ibrt_reset_synchronize_status(void)
{
    app_bt_stream_ibrt_auto_synchronize_status_set(APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_IDLE);
}

bool app_bt_stream_ibrt_auto_synchronize_on_porcess(void)
{
    bool nRet = true;
    APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_TYPE synchronize_status = app_bt_stream_ibrt_auto_synchronize_status_get();
    if (synchronize_status == APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_IDLE){
        nRet = false;
    }
    return nRet;
}

void app_bt_stream_ibrt_start_sbc_player_callback(uint8_t device_id, uint32_t status, uint32_t param)
{
    if (app_bt_stream_isrun(APP_BT_STREAM_A2DP_SBC)){
        AUDIOPLAYERS_TRACE(0,"start_sbc_player_cb trigger(%d)-->tg(%d)", param, ((APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *)param)->trigger_time);
        app_bt_stream_ibrt_set_trigger_time(device_id, (APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *)param);
    }else{
        AUDIOPLAYERS_TRACE(0,"start_sbc_player_cb try again");
        app_audio_manager_sendrequest_need_callback(
                                                    APP_BT_STREAM_MANAGER_START,BT_STREAM_MUSIC,
                                                    device_id,
                                                    MAX_RECORD_NUM,
                                                    (uint32_t)app_bt_stream_ibrt_start_sbc_player_callback,
                                                    param);
    }
}

int app_bt_stream_ibrt_start_sbc_player(uint8_t device_id, APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger)
{
    AUDIOPLAYERS_TRACE(0,"start_sbc_player tg(%d)", sync_trigger->trigger_time);
    app_audio_manager_sendrequest_need_callback(
                                                APP_BT_STREAM_MANAGER_START,BT_STREAM_MUSIC,
                                                device_id,
                                                MAX_RECORD_NUM,
                                                (uint32_t)app_bt_stream_ibrt_start_sbc_player_callback,
                                                (uint32_t)sync_trigger);
    return 0;
}

uint16_t app_bt_stream_ibrt_trigger_seq_diff_calc(int32_t dma_samples, int32_t frame_samples, int32_t total_subseq, int32_t interval)
{
    float seq_factor = 1.0f;
    if (total_subseq){
        seq_factor = (float)(dma_samples/frame_samples)/(float)total_subseq;
    }else{
        seq_factor = (float)(dma_samples/frame_samples);
    }
    return (uint16_t)(seq_factor * (float)interval);
}

#define MOBILE_LINK_PLAYBACK_INFO_TRIG_DUMMY_DMA_CNT (8)
#define SYNCHRONIZE_DATAIND_CNT_LIMIT (25)

static int synchronize_need_discards_dma_cnt = 0;
static int synchronize_dataind_cnt = 0;

int app_bt_stream_ibrt_auto_synchronize_initsync_dataind_cb_v2(uint8_t device_id, btif_media_header_t * header, unsigned char *buf, unsigned int len)
{
    bool synchronize_ok = false;
    bool discards_samples_finished = false;
    int dest_discards_samples = 0;
    uint32_t list_samples = 0;
    uint32_t curr_ticks = 0;
    A2DP_AUDIO_HEADFRAME_INFO_T headframe_info;
    APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger = &app_bt_stream_ibrt_auto_synchronize_trigger;
    POSSIBLY_UNUSED struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

    synchronize_dataind_cnt++;
    if (bts_bt_if_is_dev_link_connected(&curr_device->remote)){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2] mobile_link is connect retrigger because role switch");
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_ROLE_SWITCH), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_ROLE_SWITCH);
        return 0;
    }

    if (synchronize_dataind_cnt >= SYNCHRONIZE_DATAIND_CNT_LIMIT){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2] mobile_link is connect retrigger because CNT_LIMIT");
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SYNCHRONIZE_CNT_LIMIT), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SYNCHRONIZE_CNT_LIMIT);
        return 0;
    }

    is_need_discards_samples = false;
    dest_discards_samples = app_bt_stream_get_dma_buffer_samples()/2*synchronize_need_discards_dma_cnt;
    a2dp_audio_convert_list_to_samples(&list_samples);
    if ((int)list_samples >= dest_discards_samples){
        discards_samples_finished = true;
        a2dp_audio_discards_samples(dest_discards_samples);
    }
    a2dp_audio_decoder_headframe_info_get(&headframe_info);
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2] sample:%d->%d seq:%d sub_seq:%d/%d",
                                                      list_samples,dest_discards_samples,
                                                      headframe_info.sequenceNumber,
                                                      headframe_info.curSubSequenceNumber,
                                                      headframe_info.totalSubSequenceNumber);

    if (discards_samples_finished){
        uint32_t lock = int_lock();
        bool trig_valid = false;
        curr_ticks = bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote));
        if (sync_trigger->trigger_time > curr_ticks){
            trig_valid =  true;
        }else{
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2] trig:%x/%x", curr_ticks, sync_trigger->trigger_time);
        }
        if (trig_valid){
            synchronize_ok = true;
            tg_acl_trigger_time = sync_trigger->trigger_time;
            btdrv_syn_clr_trigger(0);
            btdrv_enable_playback_triggler(ACL_TRIGGLE_MODE);
#if BLE_AUDIO_ENABLED
            af_codec_set_device_bt_sync_source(AUD_STREAM_USE_INT_CODEC, AUD_STREAM_PLAYBACK, 0);
#endif
            bt_syn_set_tg_ticks(sync_trigger->trigger_time, bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote), BT_TRIG_SLAVE_ROLE,0,false);
        }
        int_unlock(lock);
        if (trig_valid){
            app_tws_ibrt_audio_analysis_start(sync_trigger->handler_cnt, AUDIO_ANALYSIS_CHECKER_INTERVEL_INVALID);
            app_tws_ibrt_audio_sync_start();
            app_tws_ibrt_audio_sync_new_reference(sync_trigger->factor_reference);
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2] trigger curr(%d)-->tg(%d)",
                                                                bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&curr_device->remote)),
                                                                sync_trigger->trigger_time);
            synchronize_need_discards_dma_cnt = 0;
            synchronize_dataind_cnt = 0;
            a2dp_audio_detect_first_packet_clear();
            a2dp_audio_detect_next_packet_callback_register(NULL);
            a2dp_audio_detect_store_packet_callback_register(NULL);
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2] synchronize_ok");
            return 0;
        }else{
            AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2] synchronize_failed");
#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SYNC_FAIL), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SYNC_FAIL);
            return 0;
        }
    }

    if (!synchronize_ok){
        a2dp_audio_detect_first_packet();
    }

    return 0;
}


void app_bt_stream_ibrt_mobile_link_playback_info_receive(uint8_t device_id, APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger)
{
    uint32_t tg_tick = 0;
    uint32_t next_dma_cnt = 0;
    A2DP_AUDIO_LASTFRAME_INFO_T lastframe_info;
    A2DP_AUDIO_SYNCFRAME_INFO_T sync_info;
    A2DP_AUDIO_HEADFRAME_INFO_T headframe_info;
    APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger_loc = &app_bt_stream_ibrt_auto_synchronize_trigger;
    struct BT_DEVICE_T* POSSIBLY_UNUSED p_bt_device = app_bt_get_device(device_id);
    uint32_t a2dp_session_temp = bta_tws_a2dp_get_ibrt_session(device_id);
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] session:%d hdl:%d clk:%d cnt:%d seq:%d/%d/%d", sync_trigger->a2dp_session,
                                                                                    sync_trigger->handler_cnt,
                                                                                    sync_trigger->trigger_bt_clk,
                                                                                    sync_trigger->trigger_bt_cnt,
                                                                                    sync_trigger->audio_info.sequenceNumber,
                                                                                    sync_trigger->audio_info.curSubSequenceNumber,
                                                                                    sync_trigger->audio_info.totalSubSequenceNumber);

    if (app_bt_stream_ibrt_auto_synchronize_on_porcess()){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] auto_synchronize_on_porcess skip it");
        return;
    }

    if (!app_bt_is_a2dp_streaming(device_id)){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] streaming not ready skip it");
        app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        return;
    }

    if (a2dp_session_temp != sync_trigger->a2dp_session){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] session mismatch skip it loc:%d rmt:%d", a2dp_session_temp, sync_trigger->a2dp_session);
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] session froce resume and try retrigger");
        bta_tws_a2dp_set_ibrt_session(sync_trigger->a2dp_session,device_id);
        app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        return;
    }

    if (a2dp_audio_lastframe_info_get(&lastframe_info) < 0){
        AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] lastframe not ready mismatch_stopaudio");
        app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        return;
    }
    a2dp_audio_decoder_headframe_info_get(&headframe_info);

    *sync_trigger_loc = *sync_trigger;

    sync_info.sequenceNumber = sync_trigger->audio_info.sequenceNumber;
    sync_info.timestamp = sync_trigger->audio_info.timestamp;
    sync_info.curSubSequenceNumber = sync_trigger->audio_info.curSubSequenceNumber;
    sync_info.totalSubSequenceNumber = sync_trigger->audio_info.totalSubSequenceNumber;
    sync_info.frame_samples = sync_trigger->audio_info.frame_samples;

    int32_t discard_cnt = 0;
    int16_t pk_diff = headframe_info.sequenceNumber - sync_trigger->audio_info.sequenceNumber;
    int32_t dma_mtu = app_bt_stream_get_dma_buffer_samples() / 2 / lastframe_info.frame_samples;

    if (headframe_info.totalSubSequenceNumber) {
        pk_diff *= headframe_info.totalSubSequenceNumber;
    }
    if (pk_diff > 0 && pk_diff < (MOBILE_LINK_PLAYBACK_INFO_TRIG_DUMMY_DMA_CNT + 2) * dma_mtu)
    {
        discard_cnt = (pk_diff / dma_mtu) * (-1);
    }
    else
    {
        if (a2dp_audio_synchronize_packet(&sync_info, A2DP_AUDIO_SYNCFRAME_MASK_SEQ)){
            AUDIOPLAYERS_TRACE(0,"[playback_info_receive] synchronize_packe mismatch");
#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SYNC_MISMATCH), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SYNC_MISMATCH);
            return;
        }
    }

    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] sync with master packet step1 seq:%d sub_seq:%d/%d",
                                                                  headframe_info.sequenceNumber,
                                                                  headframe_info.curSubSequenceNumber,
                                                                  headframe_info.totalSubSequenceNumber);
    is_need_discards_samples = false;
    a2dp_audio_discards_samples(lastframe_info.list_samples);
    a2dp_audio_decoder_headframe_info_get(&headframe_info);
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] sync with master packet step2 seq:%d sub_seq:%d/%d",
                                                                  headframe_info.sequenceNumber,
                                                                  headframe_info.curSubSequenceNumber,
                                                                  headframe_info.totalSubSequenceNumber);

    uint32_t btclk;
    uint16_t btcnt;
    uint32_t mobile_master_clk = 0;
    uint16_t mobile_master_cnt = 0;
    int64_t mobile_master_us = 0;

#if defined(BT_CLK_UNIT_IN_HSLOT)
    btclk = btdrv_syn_get_curr_ticks();
#else
    btclk = btdrv_syn_get_curr_ticks()/2;
#endif
    btcnt = 0;
    app_tws_ibrt_audio_mobile_clkcnt_get(device_id, btclk, btcnt,
                                         &mobile_master_clk, &mobile_master_cnt);

    mobile_master_us = btdrv_clkcnt_to_us(mobile_master_clk,mobile_master_cnt);
    uint32_t rmt_mobile_master_clk = sync_trigger->trigger_bt_clk;
    uint16_t rmt_mobile_master_cnt = sync_trigger->trigger_bt_cnt;
    int64_t rmt_mobile_master_us = 0;
    int64_t tmp_mobile_master_us = 0;
    rmt_mobile_master_us = btdrv_clkcnt_to_us(rmt_mobile_master_clk,rmt_mobile_master_cnt);

    uint32_t dma_buffer_us = 0;
    dma_buffer_us = app_bt_stream_get_dma_buffer_delay_us()/2;

    tmp_mobile_master_us = rmt_mobile_master_us;
    do{
        if (tmp_mobile_master_us - mobile_master_us >= 0){
            break;
        }
        tmp_mobile_master_us += dma_buffer_us;
        next_dma_cnt++;
    }while(1);
    next_dma_cnt += MOBILE_LINK_PLAYBACK_INFO_TRIG_DUMMY_DMA_CNT ;
    tmp_mobile_master_us += dma_buffer_us * (MOBILE_LINK_PLAYBACK_INFO_TRIG_DUMMY_DMA_CNT-1);
    synchronize_need_discards_dma_cnt = next_dma_cnt + a2dp_audio_frame_delay_get() - 1 + discard_cnt;
    synchronize_dataind_cnt = 0;
    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] loc:%08x%08x rmt:%08x%08x tg:%08x%08x", (uint32_t)((uint64_t)mobile_master_us>>32U), (uint32_t)((uint64_t)mobile_master_us&0xffffffff),
                                                                             (uint32_t)((uint64_t)rmt_mobile_master_us>>32U), (uint32_t)((uint64_t)rmt_mobile_master_us&0xffffffff),
                                                                             (uint32_t)((uint64_t)tmp_mobile_master_us>>32U), (uint32_t)((uint64_t)tmp_mobile_master_us&0xffffffff));

    tmp_mobile_master_us = tmp_mobile_master_us/SLOT_SIZE;

    tg_tick = tmp_mobile_master_us * 2;
    tg_tick &= 0x0fffffff;

    sync_trigger_loc->trigger_type = APP_TWS_IBRT_AUDIO_TRIGGER_TYPE_LOCAL;
    sync_trigger_loc->trigger_time = tg_tick;
    sync_trigger_loc->handler_cnt += next_dma_cnt;
    a2dp_audio_detect_next_packet_callback_register(app_bt_stream_ibrt_auto_synchronize_initsync_dataind_cb_v2);
    a2dp_audio_detect_first_packet();


    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] mobile clk:%x/%x tg:%x",
    bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&p_bt_device->remote))/2,mobile_master_clk,tg_tick/2);

    AUDIOPLAYERS_TRACE(0,"[AUTO_SYNCV2][INFO_RECV] master_us:%x/%x/%x dma_cnt:%d/%d", (int32_t)mobile_master_us, (int32_t)rmt_mobile_master_us, (int32_t)tmp_mobile_master_us,
                                                                         next_dma_cnt, sync_trigger_loc->handler_cnt);
}


void app_bt_stream_ibrt_set_trigger_time(uint8_t device_id, APP_TWS_IBRT_AUDIO_SYNC_TRIGGER_T *sync_trigger)
{
    uint32_t curr_ticks = 0;
    uint32_t tg_tick = sync_trigger->trigger_time;
    A2DP_AUDIO_SYNCFRAME_INFO_T sync_info;
    int synchronize_ret;
    A2DP_AUDIO_LASTFRAME_INFO_T lastframe_info;
    A2DP_AUDIO_HEADFRAME_INFO_T headframe_info;
    uint32_t a2dp_session_temp = bta_tws_a2dp_get_ibrt_session(device_id);

    if (app_bt_stream_ibrt_auto_synchronize_on_porcess()){
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] auto_synchronize_on_porcess skip it");
        return;
    }

    if (!app_bt_is_a2dp_streaming(device_id)){
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] streaming not ready skip it");
        app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        return;
    }

    if (a2dp_session_temp != sync_trigger->a2dp_session){
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] session mismatch skip it loc:%d rmt:%d", a2dp_session_temp, sync_trigger->a2dp_session);
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] session froce resume and try retrigger");
        bta_tws_a2dp_set_ibrt_session(sync_trigger->a2dp_session,device_id);
        app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        return;
    }

    if (a2dp_audio_lastframe_info_get(&lastframe_info) < 0){
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] lastframe not ready mismatch_stopaudio");
        app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        return;
    }

    struct BT_DEVICE_T* POSSIBLY_UNUSED p_bt_device = app_bt_get_device(device_id);

    if (a2dp_audio_decoder_headframe_info_get(&headframe_info) < 0){
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] lastframe not ready mismatch_stopaudio");
        app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        goto exit;
    }
    AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] info base_seq:%d/%d", headframe_info.sequenceNumber, sync_trigger->sequenceNumberStart);

    a2dp_audio_detect_next_packet_callback_register(NULL);
    a2dp_audio_detect_store_packet_callback_register(NULL);

    sync_info.sequenceNumber = sync_trigger->sequenceNumberStart;

    synchronize_ret = 0;
    if ((headframe_info.sequenceNumber>sync_trigger->sequenceNumberStart)
        &&((headframe_info.sequenceNumber-sync_trigger->sequenceNumberStart)<APP_BT_STREAM_MISMATCH_PACKET_THRESHOLD))
    {
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] synchronize_packet failed");
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] do_not_retrigger");
        uint8_t diff_subframe = 0;
        if (0 == headframe_info.totalSubSequenceNumber)
        {
            diff_subframe = headframe_info.sequenceNumber-sync_trigger->sequenceNumberStart;
        }
        else
        {
            diff_subframe = (headframe_info.sequenceNumber-sync_trigger->sequenceNumberStart)*headframe_info.totalSubSequenceNumber;
        }
        app_tws_ibrt_audio_analysis_set_refill_frames(diff_subframe);
    }
    else
    {
        synchronize_ret = a2dp_audio_synchronize_packet(&sync_info, A2DP_AUDIO_SYNCFRAME_MASK_SEQ);
    }
    if (synchronize_ret){
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] synchronize_packet failed");
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] force_audio_retrigger");
        app_bt_stream_ibrt_auto_synchronize_stop();
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SYNC_FAIL), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SYNC_FAIL);
        goto exit;
    }

    curr_ticks = bt_syn_get_curr_ticks(bts_ibrt_if_get_dev_ibrt_handle(&p_bt_device->remote));
    if (tg_tick < curr_ticks){
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] synchronize tick failed:%x->%x", curr_ticks, tg_tick);
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] force_audio_retrigger");
        app_bt_stream_ibrt_auto_synchronize_stop();
#if !defined(BQB_PTS_TEST)
        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_SYNC_FAIL), __func__, (unsigned)__LINE__);
#endif
        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_SYNC_FAIL);
        goto exit;
    }
    sync_info.sequenceNumber = sync_trigger->audio_info.sequenceNumber;
    sync_info.timestamp = sync_trigger->audio_info.timestamp;
    sync_info.curSubSequenceNumber = sync_trigger->audio_info.curSubSequenceNumber;
    sync_info.totalSubSequenceNumber = sync_trigger->audio_info.totalSubSequenceNumber;
    sync_info.frame_samples = sync_trigger->audio_info.frame_samples;

    if (bts_ibrt_if_is_ibrt_link_connected(&p_bt_device->remote)){
        if (app_bt_stream_isrun(APP_BT_STREAM_A2DP_SBC)){
            if (sync_trigger->trigger_type == APP_TWS_IBRT_AUDIO_TRIGGER_TYPE_INIT_SYNC){
                AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] TRIGGER_TYPE_INIT_SYNC needskip:%d", sync_trigger->trigger_skip_frame);
                //limter to water line upper
                uint32_t list_samples = 0;
                uint32_t limter_water_line_samples = 0;
                limter_water_line_samples = (a2dp_audio_dest_packet_mut_get() * lastframe_info.list_samples);
                a2dp_audio_convert_list_to_samples(&list_samples);
                AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] synchronize:%d/%d", list_samples, limter_water_line_samples);
                if (list_samples > limter_water_line_samples){
                    is_need_discards_samples = true;
                    // AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] skip discards:%d", list_samples - limter_water_line_samples);
                    // a2dp_audio_discards_samples(list_samples - limter_water_line_samples);
                }
                app_bt_stream_ibrt_auto_synchronize_initsync_start(device_id, sync_trigger);
                app_bt_stream_ibrt_auto_synchronize_status_set(APP_TWS_IBRT_AUDIO_SYNCHRONIZE_STATUS_SYNCOK);
                // Diagnostic only: native IBRT sync accepted, not proof of audible PCM.
                AUDIOPLAYERS_TRACE(0, "[NTT_A2DP_SYNC] SLAVE_NATIVE_SYNC_OK dev=%d trigger_tick=%u",
                                   device_id, (unsigned int)tg_tick);
            }
        }else if (!app_bt_stream_isrun(APP_BT_STREAM_HFP_PCM)){
            AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] sbc player not active, so try to start it");
            app_bt_stream_ibrt_auto_synchronize_trigger = *sync_trigger;
            app_bt_stream_ibrt_audio_mismatch_stopaudio(device_id);
        }
    }else{
        AUDIOPLAYERS_TRACE(0,"[STRM_TRIG][A2DP][IBRT] Not Connected");
    }
exit:
    return;
}

void app_bt_stream_ibrt_audio_mismatch_resume(uint8_t device_id)
{
    ibrt_a2dp_status_t a2dp_status;

    POSSIBLY_UNUSED struct BT_DEVICE_T *curr_device = app_bt_get_device(device_id);

    bta_tws_ibrt_a2dp_sync_get_status(device_id, &a2dp_status);

    AUDIOPLAYERS_TRACE(0,"[MISMATCH] resume state:%d", a2dp_status.state);

    if (a2dp_status.state == BT_A2DP_STREAM_STATE_STREAMING){
        if (bts_bt_if_is_dev_link_connected(&curr_device->remote)){
            AUDIOPLAYERS_TRACE(0,"[MISMATCH] resume find role switch so force retrigger");
#if !defined(BQB_PTS_TEST)
            AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_ROLE_SWITCH), __func__, (unsigned)__LINE__);
#endif
            app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_ROLE_SWITCH);
        }else{
            app_tws_ibrt_audio_sync_mismatch_resume_notify(device_id);
        }
    }
}

void app_bt_stream_ibrt_audio_mismatch_stopaudio_cb(uint8_t device_id, uint32_t status, uint32_t param)
{
    AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio_cb");

    if (app_bt_stream_isrun(APP_BT_STREAM_A2DP_SBC)){
        AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio_cb try again");
        app_audio_manager_sendrequest_need_callback(
                                                    APP_BT_STREAM_MANAGER_STOP,BT_STREAM_MUSIC,
                                                    device_id,
                                                    MAX_RECORD_NUM,
                                                    (uint32_t)app_bt_stream_ibrt_audio_mismatch_stopaudio_cb,
                                                    (uint32_t)NULL);
    }else{
        app_bt_stream_ibrt_audio_mismatch_resume(device_id);
    }
}

int app_bt_stream_ibrt_audio_mismatch_stopaudio(uint8_t device_id)
{
    ibrt_a2dp_status_t a2dp_status;
    POSSIBLY_UNUSED struct BT_DEVICE_T* curr_device = app_bt_get_device(device_id);

    bta_tws_ibrt_a2dp_sync_get_status(device_id, &a2dp_status);

    AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio state:%d sco:%d sbc:%d media:%d", a2dp_status.state,
                                                 app_audio_manager_hfp_is_active(device_id),
                                                 app_audio_manager_a2dp_is_active(device_id),
                                                 app_bt_stream_isrun(APP_PLAY_BACK_AUDIO));

    if (a2dp_status.state == BT_A2DP_STREAM_STATE_STREAMING){
        if (app_audio_manager_a2dp_is_active(device_id)){
            AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio");
            app_audio_sendrequest_param(APP_BT_STREAM_A2DP_SBC, (uint8_t)APP_BT_SETTING_RESTART, 0, APP_SYSFREQ_52M);
            app_bt_stream_ibrt_audio_mismatch_resume(device_id);
        }else{
            if (bts_ibrt_if_is_profile_exchanged(&curr_device->remote)){
                if (!bt_media_is_music_media_active()){
                    AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio not active resume it & force retrigger");
#if !defined(BQB_PTS_TEST)
                    AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_PLAYER_NOT_ACTIVE), __func__, (unsigned)__LINE__);
#endif
                    app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_PLAYER_NOT_ACTIVE);
                }else{
                    if (app_bt_stream_isrun(APP_PLAY_BACK_AUDIO)
#ifdef MEDIA_PLAYER_SUPPORT
                        &&app_play_audio_get_aud_id() == AUDIO_ID_BT_MUTE
#endif
                        ){
                        AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio resum on process skip it");
                    }else{
                        AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio cancel_media and force retrigger");
#if !defined(BQB_PTS_TEST)
                        AUDIOPLAYERS_TRACE(0, "[NTT_RETRIGGER] src=AUTO_SYNC reason=%u func=%s line=%u", (unsigned)(RETRIGGER_BY_UNKNOW), __func__, (unsigned)__LINE__);
#endif
                        app_ibrt_if_force_audio_retrigger(RETRIGGER_BY_UNKNOW);
                    }
                }
            }else{
                AUDIOPLAYERS_TRACE(0,"[MISMATCH] stopaudio profile not exchanged skip it");
            }
        }
    }

    return 0;
}
#endif
