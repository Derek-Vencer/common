/*
 * singleWiredUart.c
 *
 *  Created on: 2026年3月5日
 *      Author: liugenlin
 */
#include <stdint.h>
#include <stddef.h>
#include "tgt_hardware.h"
#include "hal_trace.h"
#include "string.h"
#include "cmsis_os.h"
#include "cmsis.h"
#include "cqueue.h"
#include "apps.h"
#include "string.h"
#include "bluetooth_bt_api.h"
#include "bluetooth_ble_api.h"
#include "app_bt_func.h"
#include "app_factory.h"
#include "factory_section.h"
#include "app_battery.h"
#include "apps.h"
#include "app_media_player.h"
#include "bt_common_define.h"
#include "audio_cfg.h"
#include "btapp.h"
#include "factory_section.h"
#include "ota_control.h"
#ifdef IBRT
#include "app_ibrt_internal.h"
#include "earbud_ux_api.h"
#include "app_tws_ibrt_cmd_handler.h"
#include "bts_core_if.h"
#endif

#if defined(IBRT)
#include "app_ibrt_internal.h"
#include "app_ibrt_customif_ui.h"
#include "app_ibrt_voice_report.h"
#include "bts_core_if.h"
#include "bts_tws_if.h"
#if defined(IBRT_UI)
#include "earbud_ux_api.h"
#include "app_tws_ibrt_ui_test.h"
#include "app_ibrt_tws_ext_cmd.h"
#include "app_ibrt_auto_test.h"
#endif
#endif

#include "nvrecord_bt.h"
#include "nvrecord_env.h"
#include "ICP1205.h"
#include "app_thread.h"
#include "communication_svr.h"
#include "earbud_ux_duplicate_api.h"
#include "bts_tws_if.h"
#include "app_ui_api.h"
#include "app_ui_param_config.h"
#include "app_bt.h"
#include "bts_bt_conn.h"
#include "ota_spp.h"
#include "hal_bootmode.h"
#include "pmu.h"

#ifdef IBRT
#include "app_ibrt_customif_cmd.h"
extern "C" bool ntt_auto_pairing_led_active(void);
#endif

#include "hal_sleep.h"
#include "charger_with_icp1205.h"
// 串口空闲定时器
static osTimerId uart_idle_timer_id = NULL;
// 空闲超时时间（5秒）
#define UART_IDLE_TIMEOUT_MS 2000
/* Test20: one extra boot-only check for temporary 1-Wire silence. */
#define NTT_BOOT_PAIR_UART_GRACE_MS 3000
extern "C" bool ntt_pairing_case_boot_uart_grace_allowed(void);
static bool s_ntt_boot_pair_uart_grace_used = false;
// 空闲超时回调函数
static void uart_idle_timeout_callback(void const *argument);
void uart_idle_detection_init(void);
uint8_t getPeerBattery(void);
static uint8_t g_case_state = 1;   // 1=open, 0=close
extern void app_ibrt_customif_cmd_sync_battery_level(uint8_t current_level);
extern uint8_t app_ibrt_customif_get_tws_peer_battery_level(void);
extern uint8_t app_ibrt_customif_get_tws_peer_box_battery_level(void);
extern void earBudsCloseOff_PowerOff_StartTimer(void);
extern bool ntt_manual_pairing_mode;
/* UART case-lid edge state; initialized CLOSED to accept first real OPEN. */
static bool s_ntt_pair_case_open_latched = false;
extern "C" bool ntt_pairing_case_can_start(void);
extern "C" bool ntt_pairing_both_in_case_allowed(void);
extern "C" void ntt_pairing_case_new_open(void);

extern "C" uint8_t icp1205_get_chrg_sts2(void);
// 定时器定义
osTimerDef(UART_IDLE_TIMER, uart_idle_timeout_callback);
extern "C" void app_ibrt_if_init_open_box_state_for_evb(void);
bool ntt_case_open_pending = false;
//#define DISABLE_GOC_UART_LOG
static void wired_uart_remove_all_phone_paired_list(void);
extern void handleSetEqIndex(uint8_t index);
extern "C" void ntt_audio_output_mute_refresh(void);
bool ntt_open_case_idle_reboot_needed = false;
//static void box_battery_nv_reset(void);
bool ntt_first_no_mobile_pair_mode = false;
extern void app_ibrt_start_power_on_tws_pairing(void);
extern void ntt_case_open_reconnect_mobile_start(void);
extern "C" void ntt_case_state_sync_local_update(bool in_case);
static bool aiWang_disconnect_second_phone_for_pairing(void);
extern "C" void ntt_case_poweroff_start_timer(void);
#define NTT_BOOT_CASE_CHECK_MS 100
static osTimerId ntt_boot_case_timer = NULL;
static void ntt_boot_case_check_cb(void const *arg);
osTimerDef(NTT_BOOT_CASE_CHECK, ntt_boot_case_check_cb);

extern bool ntt_charging_pwron_pending_shutdown;
#define NTT_BOX_BATTERY_CASE_INTERVAL_MS 5000

#define NTT_BOX_TWS_RECONNECT_INTERVAL_MS    3000
static uint32_t ntt_last_box_tws_reconnect_tick = 0;

static uint32_t ntt_last_box_battery_case_tick = 0;
static uint32_t s_ntt_pair_led_cmd_tick = 0;
static bool s_ntt_pair_led_cmd_valid = false;
extern "C" bool ntt_auto_pairing_led_active(void);
extern bool ntt_user_manual_pairing_request;
#define NTT_DEFAULT_BT_NAME     "nwm CLIPS"

#ifdef DISABLE_GOC_UART_LOG

#undef printf
#define printf(...)

#undef DBGPRINT
#define DBGPRINT(...)

#else

#undef printf
#define printf(fmt, ...) \
    hal_trace_printf(0, "[goc-uart] " fmt, ##__VA_ARGS__)

#undef DBGPRINT
#define DBGPRINT(fmt, ...) \
    hal_trace_printf(2, "[goc-uart] " fmt, ##__VA_ARGS__)

#endif

static bool g_ntt_ota_reboot_boot = false;
static bool g_ntt_ota_reboot_checked = false;
/* Test13: independent, time-limited OTA mobile reconnect authorization. */
static bool g_ntt_ota_mobile_reconnect_pending = false;
static uint32_t g_ntt_ota_mobile_reconnect_start_tick = 0;

extern "C" bool ntt_ota_mobile_reconnect_authorized(void)
{
    if (!g_ntt_ota_mobile_reconnect_pending)
        return false;

    if (app_bt_ibrt_has_mobile_link_connected() ||
        TICKS_TO_MS(hal_sys_timer_get() - g_ntt_ota_mobile_reconnect_start_tick) > 30000)
    {
        g_ntt_ota_mobile_reconnect_pending = false;
        return false;
    }

    return true;
}


//format
// 55 aa  cmd  chanl_index  00 data
#define 		FRAME_HEADER_1						0x55
#define 		FRAME_HEADER_2						0xAA

//Transparent command: CMID
////////////GET////////////////////////
#define 		CMD_CASE_STATE							0x00
#define			CMD_HANDSHAKE   	  		            0x01		  //Handshake instruction
#define			CMD_GET_STATE   						0x02		  //Get headphone status
#define			CMD_GET_MAC  	  		    		    0x03		  //Obtain the MAC address of the earphones
#define   	    CMD_GET_EAR_POWER						0x04		  //Get headphone battery level

////////////SET/////////////////////
#define 		CMD_NONE_CASE						    0x05
#define			CMD_POWER_OFF    						0x06		  //Headphones enter shipping
#define			CMD_OPEN_CASE   						0x07
#define			CMD_CLOSE_CASE   						0x08
#define 		CMD_EAR_RESET						    0x09
#define			CMD_SET_MAC  	  		    		    0x0A		  //Set headphone MAC address
#define			CMD_PEER_EAR						    0x0B
#define 		CMD_VOICE_INDICAT						0x0C		  //Switch voice prompts
#define         CMD_SET_EARBUD_SHIP_MOD                 0x0D
#define         CMD_SET_EARBUD_ENTER_PAIR               0x0E
#define         CMD_SEND_BOX_BATTERY_LEVEL              0x0F
#define         CMD_SEND_DUT_MODE                       0x10
#define         CMD_SEND_EAR_PUTIN                      0x11
#define         CMD_SEND_DTM_MODE                       0x12

typedef enum {
	PARSE_IDLE,
	PARSE_HEAD,
	PARSE_CMD,
	PARSE_PAYLOAD,
	PARSE_CRC
}PARSE_STATE;

//static enum PARSE_STATE parSeState = PARSE_IDLE;

typedef struct {
	uint8_t getBatteryOK;
	uint8_t leftEarBudsBattery;
	uint8_t rightEarBudsBattery;
	uint8_t boxChargerBattery;
	uint8_t boxLidsStates;
	uint8_t boxSoftVersion[16+1];
	uint8_t boxIsOpen;
    bool    needOpenEarbuds;
} BOX_STATUS;

extern void app_tws_ibrt_update_info(ibrt_role_e ibrtRole,bt_bdaddr_t *ibrtPeerAddr);

extern void aiWangSetBoxVersion(uint8_t *data, uint8_t len);

extern void earBudsCloseOff_PogonIn_StartTimer(void);
extern void earBudsCloseOff_PogonIn_StopTimer(void);

#define LEFT_BUDS  0
#define RIGHT_BUDS 1
#define MAX_RX_SIZE  64
static uint8_t  isRightEarbuds = 0xFF; //unknown odd  right , even left
static uint8_t  wiredUartInitFlag  = FALSE;
static uint8_t  wiredUartReceiveData[MAX_RX_SIZE];
static BOX_STATUS  boxChargerStatus  ;
static bool box_battery_cache_valid = false;
static bool box_battery_update_enable = true;

static uint8_t uart_rx_handle_data_count = 0;
/************************************************/
/************************************************/

// Pogo Pin 状态
typedef enum {
    POGO_PIN_STATE_UNKNOWN = 0,
    POGO_PIN_STATE_INSERTED,
    POGO_PIN_STATE_REMOVED
} pogo_pin_state_t;

// 全局状态变量
static pogo_pin_state_t current_pogo_state = POGO_PIN_STATE_UNKNOWN;
static osThreadId pogo_monitor_thread_id = NULL;
static bool pogo_monitor_running = false;

void set_er_inbox_status(uint8_t status);

static void ntt_boot_case_check_cb(void const *arg)
{
    uint8_t reg10 = 0xFF;
    uint8_t sts2 = 0xFF;
    int charging = app_battery_is_charging();
    bool latch = pmu_ntt_case_closed_latch_get();
    uint32_t ret = readDataFrom_ICP1205(ICP1205_COMM_CON,&reg10,1);
    sts2 = icp1205_get_chrg_sts2();

    DBGPRINT("[NTT_BOOT_CASE] charging=%d latch=%d reg10=0x%02X sts2=0x%02X ret=%u",charging,latch,reg10,sts2,(unsigned)ret);
}

/**
 * @brief 初始化 Pogo Pin 检测引脚
 * @return true - 初始化成功，false - 初始化失败
 */
bool pogo_pin_init(void)
{
    // 检查配置是否有效
    if (app_battery_ext_charger_detecter_cfg.pin == HAL_IOMUX_PIN_NUM) {
        DBGPRINT("[POGO] Pogo Pin detection not configured");
        return false;
    }
    
    // 初始化引脚功能
    hal_iomux_init((struct HAL_IOMUX_PIN_FUNCTION_MAP *)&app_battery_ext_charger_detecter_cfg, 1);
    
    // 设置为输入模式
    hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin, HAL_GPIO_DIR_IN, 1);
    
    DBGPRINT("[POGO] Pogo Pin detection initialized successfully");
    return true;
}

/**
 * @brief 获取 Pogo Pin 状态（带去抖）
 * @param debounce_ms 去抖时间（毫秒）
 * @return POGO_PIN_STATE_INSERTED - Pogo Pin 插入
 *         POGO_PIN_STATE_REMOVED - Pogo Pin 未插入
 *         POGO_PIN_STATE_UNKNOWN - 状态未知
 */
pogo_pin_state_t get_pogo_pin_state(uint32_t debounce_ms)
{
    if (app_battery_ext_charger_detecter_cfg.pin == HAL_IOMUX_PIN_NUM) {
        return POGO_PIN_STATE_UNKNOWN;
    }
    
    // 第一次读取
    uint8_t first_state = hal_gpio_pin_get_val((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin);
    
    // 延时去抖
    osDelay(debounce_ms);
    
    // 第二次读取
    uint8_t second_state = hal_gpio_pin_get_val((enum HAL_GPIO_PIN_T)app_battery_ext_charger_detecter_cfg.pin);
    
    // 两次状态一致才确认
    if (first_state == second_state) {
        // 根据硬件设计调整逻辑，这里假设低电平表示插入
        return (first_state == 0) ? POGO_PIN_STATE_INSERTED : POGO_PIN_STATE_REMOVED;
    }
    
    return POGO_PIN_STATE_UNKNOWN;
}

/**
 * @brief Pogo Pin 状态监控线程
 * @param argument 线程参数（未使用）
 */
static void pogo_pin_monitor_thread(void const *argument)
{
    DBGPRINT("[POGO] Pogo Pin monitor thread started");
    pogo_monitor_running = true;
    
    while (pogo_monitor_running) {
        // 每500毫秒检测一次
        osDelay(500);
#if 0        
        // 获取 Pogo Pin 状态（10ms 去抖）
        pogo_pin_state_t new_state = get_pogo_pin_state(10);
        
        // 状态变化时输出日志
        if (new_state != current_pogo_state) {
            current_pogo_state = new_state;
            
            switch (current_pogo_state) {
                case POGO_PIN_STATE_INSERTED:
                    DBGPRINT("[POGO] Pogo Pin inserted - Earbud in case");
                    // 执行插入时的操作
                    // 例如：启动充电、进入低功耗模式等
                    break;
                    
                case POGO_PIN_STATE_REMOVED:
                    DBGPRINT("[POGO] Pogo Pin removed - Earbud out of case");
                    // 执行移除时的操作
                    // 例如：停止充电、开始蓝牙广播等
                    break;
                    
                case POGO_PIN_STATE_UNKNOWN:
                    DBGPRINT("[POGO] Pogo Pin state unknown");
                    break;
            }
        }

#else
		if(POGO_PIN_STATE_INSERTED != current_pogo_state) {
            current_pogo_state = POGO_PIN_STATE_INSERTED;
		}
		uart_rx_handle_data_count ++;
		if(uart_rx_handle_data_count >= 10)
		{
			DBGPRINT("@@@@@@@@@pogo out stop");
			
			communication_stop();
			hal_sleep_start_stats(10000, 10000);
			uart_rx_handle_data_count = 0;
			break;
			
		}
#endif
    }
	osDelay(200);
	//app_bt_ME_ControlSleepMode(1);
#if 1
	// 重置蓝牙连接参数，确保进入低功耗模式
        struct BT_DEVICE_T *device = app_bt_get_device(BT_DEVICE_ID_1);
        if (device && device->acl_is_connected) {
            // 先禁用所有策略
            app_bt_Me_SetLinkPolicy(device->acl_conn_hdl, BTIF_BLP_DISABLE_ALL);
            osDelay(50);
            // 再启用Sniff模式
            app_bt_Me_SetLinkPolicy(device->acl_conn_hdl, BTIF_BLP_SNIFF_MODE);
        }

#else
	app_bt_ME_ControlSleepMode(0);
	osDelay(200);
	app_bt_ME_ControlSleepMode(1);

#endif
	
    DBGPRINT("[POGO] Pogo Pin monitor thread exited");
}

// 线程定义
osThreadDef(pogo_pin_monitor_thread, osPriorityNormal, 1, 1024, "pogo_monitor");

/**
 * @brief 启动 Pogo Pin 监控
 * @return true - 启动成功，false - 启动失败
 */
bool start_pogo_pin_monitor(void)
{
    // 初始化 Pogo Pin 检测
    if(0){
	    if (!pogo_pin_init()) {
	        return false;
	    }
	}
    
    // 创建监控线程
    pogo_monitor_thread_id = osThreadCreate(osThread(pogo_pin_monitor_thread), NULL);
    if (pogo_monitor_thread_id == NULL) {
        DBGPRINT("[POGO] Failed to create Pogo Pin monitor thread");
        return false;
    }
    
    DBGPRINT("[POGO] Pogo Pin monitor started");
    return true;
}

/**
 * @brief 停止 Pogo Pin 监控
 */
void stop_pogo_pin_monitor(void)
{
    if (pogo_monitor_running) {
        pogo_monitor_running = false;
        
        if (pogo_monitor_thread_id != NULL) {
            osThreadTerminate(pogo_monitor_thread_id);
            pogo_monitor_thread_id = NULL;
        }
        
        DBGPRINT("[POGO] Pogo Pin monitor stopped");
    }
}

/************************************************/


static const uint8_t crc8_table[256] =
{
	0x00,0x07,0x0E,0x09,0x1C,0x1B,0x12,0x15,
	0x38,0x3F,0x36,0x31,0x24,0x23,0x2A,0x2D,
	0x70,0x77,0x7E,0x79,0x6C,0x6B,0x62,0x65,
	0x48,0x4F,0x46,0x41,0x54,0x53,0x5A,0x5D,
	0xE0,0xE7,0xEE,0xE9,0xFC,0xFB,0xF2,0xF5,
	0xD8,0xDF,0xD6,0xD1,0xC4,0xC3,0xCA,0xCD,
	0x90,0x97,0x9E,0x99,0x8C,0x8B,0x82,0x85,
	0xA8,0xAF,0xA6,0xA1,0xB4,0xB3,0xBA,0xBD,
	0xC7,0xC0,0xC9,0xCE,0xDB,0xDC,0xD5,0xD2,
	0xFF,0xF8,0xF1,0xF6,0xE3,0xE4,0xED,0xEA,
	0xB7,0xB0,0xB9,0xBE,0xAB,0xAC,0xA5,0xA2,
	0x8F,0x88,0x81,0x86,0x93,0x94,0x9D,0x9A,
	0x27,0x20,0x29,0x2E,0x3B,0x3C,0x35,0x32,
	0x1F,0x18,0x11,0x16,0x03,0x04,0x0D,0x0A,
	0x57,0x50,0x59,0x5E,0x4B,0x4C,0x45,0x42,
	0x6F,0x68,0x61,0x66,0x73,0x74,0x7D,0x7A,
	0x89,0x8E,0x87,0x80,0x95,0x92,0x9B,0x9C,
	0xB1,0xB6,0xBF,0xB8,0xAD,0xAA,0xA3,0xA4,
	0xF9,0xFE,0xF7,0xF0,0xE5,0xE2,0xEB,0xEC,
	0xC1,0xC6,0xCF,0xC8,0xDD,0xDA,0xD3,0xD4,
	0x69,0x6E,0x67,0x60,0x75,0x72,0x7B,0x7C,
	0x51,0x56,0x5F,0x58,0x4D,0x4A,0x43,0x44,
	0x19,0x1E,0x17,0x10,0x05,0x02,0x0B,0x0C,
	0x21,0x26,0x2F,0x28,0x3D,0x3A,0x33,0x34,
	0x4E,0x49,0x40,0x47,0x52,0x55,0x5C,0x5B,
	0x76,0x71,0x78,0x7F,0x6A,0x6D,0x64,0x63,
	0x3E,0x39,0x30,0x37,0x22,0x25,0x2C,0x2B,
	0x06,0x01,0x08,0x0F,0x1A,0x1D,0x14,0x13,
	0xAE,0xA9,0xA0,0xA7,0xB2,0xB5,0xBC,0xBB,
	0x96,0x91,0x98,0x9F,0x8A,0x8D,0x84,0x83,
	0xDE,0xD9,0xD0,0xD7,0xC2,0xC5,0xCC,0xCB,
	0xE6,0xE1,0xE8,0xEF,0xFA,0xFD,0xF4,0xF3
};


uint8_t crc8(const uint8_t *data, uint32_t length)
{
    uint8_t crc = 0x00;
    while (length--)
    {
        crc = crc8_table[crc ^ *data];
        data++;
    }
    return crc;
}

static uint8_t g_tws_peer_battery_percent = 0xFF;

void set_tws_peer_battery_percent(uint8_t battery)
{
    if (battery <= 100)
    {
        g_tws_peer_battery_percent = battery;
    }
}

uint8_t get_tws_peer_battery_percent(void)
{
    return g_tws_peer_battery_percent;
}

#define PAIR_NOTIFY_REPEAT_COUNT    10
#define NTT_PAIR_LED_CMD_WINDOW_MS 1000
void wired_uart_get_battery_level(void);

extern "C" void ntt_pair_led_auto_report_fix9(void)
{
    if (!ntt_auto_pairing_led_active() || !s_ntt_pair_led_cmd_valid)
    {
        DBGPRINT("[PAIR_LED_FIX9] skip: auto pairing inactive or no 0x0F");
        return;
    }
    uint32_t elapsed = TICKS_TO_MS(hal_sys_timer_get() - s_ntt_pair_led_cmd_tick);
    if (elapsed >= NTT_PAIR_LED_CMD_WINDOW_MS)
    {
        DBGPRINT("[PAIR_LED_FIX9] skip: 0x0F age=%u ms", (unsigned)elapsed);
        return;
    }
    DBGPRINT("[PAIR_LED_FIX9] auto report 0x0F age=%u ms", (unsigned)elapsed);
    wired_uart_get_battery_level();
}

void wired_uart_get_battery_level(void)
{
    uint8_t buff5[5] = {0};

    int8_t raw_level = 0;
    uint8_t report_level = 0;

    uint8_t pair_success_status = 0;
    uint8_t enter_pair_status = 0;
    uint8_t pair_status = 0;

    bool tws_connected = false;
    bool general_accessible = false;
    bool limit_pair_notify = false;
    bool allow_send = true;
    bool latch = pmu_ntt_case_closed_latch_get();

    btif_accessible_mode_t access_mode = BTIF_BAM_NOT_ACCESSIBLE;

    /*
     * Pair status transmission control.
     */
    static uint8_t s_last_pair_status = 0xFF;
    static uint8_t s_pair_status_send_count = 0;
    static bool s_last_pair_notify_limit = false;

    /*
    * NTT R5:
    * Send pair_status=2 only once per pairing session.
    */
    static bool s_pair_led_2_sent = false;

    raw_level = app_battery_current_level();

    static int8_t s_last_tws_connected = -1;

    tws_connected = bts_tws_if_is_tws_link_connected();

    if (s_last_tws_connected != (int8_t)tws_connected)
    {
        s_last_tws_connected = (int8_t)tws_connected;
    }

    /* TWS/APP uses precise percent; keep raw_level for case protocol conversion. */
    app_ibrt_customif_cmd_sync_battery_level(app_battery_get_precise_percent());


    /*
     * Convert the battery level to the charging case format.
     */
    if (raw_level < 0)
    {
        report_level = 0;
    }
    else if (raw_level >= 90)
    {
        report_level = 9;
    }
    else
    {
        report_level = (uint8_t)(raw_level / 10);
    }

    /*
     * Get current pairing states.
     */
    pair_success_status = get_pair_status();

    enter_pair_status = get_er_discover_connectable_status();

    access_mode = app_bt_get_curr_access_mode();

    general_accessible = (access_mode == BTIF_BAM_GENERAL_ACCESSIBLE);

    /*
     * Pairing status reporting must not change manual pairing authorization.
     * Access mode may temporarily be CONNECTABLE_ONLY while the pairing UI
     * transitions to GENERAL_ACCESSIBLE after an explicit 0x0E request.
     * Authorization is managed by pairing entry and actual exit/cancel paths.
     */

    tws_connected = bts_tws_if_is_tws_link_connected();


    DBGPRINT("[NTT_PAIR] get status tws_connected=%u success=%u enter=%u manual=%u "
        "access=%u general=%u pair_status=%u limit=%u",
        tws_connected,
        pair_success_status,
        enter_pair_status,
        ntt_manual_pairing_mode,
        (uint8_t)access_mode,
        general_accessible,
        pair_status,
        limit_pair_notify);

    /*
    * Charging case pairing status:
    *
    * 0 = Normal
    * 1 = Pairing finished -> stop LED
    * 2 = Pairing in progress -> blink LED
    *
    * Pair-finished status must have highest priority
    * because BES access mode changes asynchronously.
    */
    if (pair_success_status != 0)
    {
        pair_status = 1;
    }
    else if (tws_connected && ((enter_pair_status != 0) || ntt_manual_pairing_mode || general_accessible || ntt_auto_pairing_led_active()))
    {
        pair_status = 2;
    }
    else
    {
        pair_status = 0;
    }

    /*
     * Limit repeated reports while entering pairing,
     * manually pairing, generally accessible, or
     * reporting pairing success.
     */
    limit_pair_notify = (enter_pair_status != 0) || ntt_manual_pairing_mode || general_accessible || ntt_auto_pairing_led_active() || (pair_success_status != 0);

    /*
    * Pairing-in-progress:
    * pair_status = 2
    * must continuously report to charging case.
    *
    * Only pairing-success:
    * pair_status = 1
    * is limited to PAIR_NOTIFY_REPEAT_COUNT.
    */
    limit_pair_notify = pair_status == 1;

    DBGPRINT(
        "[NTT_PAIR] success=%u enter=%u manual=%u "
        "access=%u general=%u pair_status=%u limit=%u",
        pair_success_status,
        enter_pair_status,
        ntt_manual_pairing_mode,
        (uint8_t)access_mode,
        general_accessible,
        pair_status,
        limit_pair_notify);

    /*
     * Reset the counter when entering a limited
     * notification state.
     */
    if (limit_pair_notify && !s_last_pair_notify_limit)
    {
        s_pair_status_send_count = 0;

        DBGPRINT( "[BOX_BAT] Pair notify limit entered, reset send count");
    }

    /*
     * Reset the counter whenever pair status changes.
     */
    if (pair_status != s_last_pair_status)
    {
        DBGPRINT(
            "[BOX_BAT] Pair status changed %u -> %u, "
            "reset send count",
            s_last_pair_status,
            pair_status);

        s_last_pair_status = pair_status;
        s_pair_status_send_count = 0;
    }

    s_last_pair_notify_limit = limit_pair_notify;

    /*
     * Limit identical pairing reports to three times.
     */
    if (limit_pair_notify)
    {
        allow_send = (s_pair_status_send_count < PAIR_NOTIFY_REPEAT_COUNT);
    }
    else
    {
        /*
         * Normal mode continuously reports battery
         * and pair status.
         */
        allow_send = true;
        s_pair_status_send_count = 0;
    }

    DBGPRINT("[BOX_BAT] allow_send =%d, write pair status = %d latch=%d",allow_send, pair_status, latch);

    if (allow_send)
    {        
        /*
         * Old protocol:
         * 55 AA BAT PAIR CRC
         */
        buff5[0] = 0x55;
        buff5[1] = 0xAA;
        buff5[2] = report_level;
        buff5[3] = pair_status;
        buff5[4] = crc8(buff5, 4);

        if (!latch)
        {
            bool skip_pair_led_tx = false;

            /*
            * NTT R5:
            * Only send pair_status=2 once.
            */
            if (pair_status == 2)
            {
                if (s_pair_led_2_sent)
                {
                    skip_pair_led_tx = true;
                    DBGPRINT("[PAIR_LED_R5] SKIP duplicate pair=2");
                }
            }

            if (!skip_pair_led_tx)
            {
                communication_send_buf(buff5, sizeof(buff5));

                if (pair_status == 2)
                {
                    s_pair_led_2_sent = true;
                    DBGPRINT("[PAIR_LED_R5] SEND first pair=2");
                }
                else if (pair_status == 1)
                {
                    /*
                    * Pairing success.
                    */
                    s_pair_led_2_sent = false;
                    DBGPRINT("[PAIR_LED_R5] SEND pair=1, reset");
                }
                else if (pair_status == 0)
                {
                    /*
                    * Pairing exit.
                    */
                    s_pair_led_2_sent = false;
                    DBGPRINT("[PAIR_LED_R5] SEND pair=0, reset");
                }
            }
        }

        /*
         * Count reports only while pairing notification
         * limiting is active.
         */
        if (limit_pair_notify)
        {
            s_pair_status_send_count++;

            /*
             * Clear the one-shot pairing success state
             * after three reports.
             */
            if ((pair_success_status != 0) && (s_pair_status_send_count >= PAIR_NOTIFY_REPEAT_COUNT))
            {
                set_pair_status(0);

                DBGPRINT(
                    "[BOX_BAT] Pair success reported "
                    "%u times, clear success status",
                    s_pair_status_send_count);
            }
        }

        DBGPRINT(
            "[BOX_BAT] Send level=%u pair=%u "
            "count=%u/%u success=%u enter=%u "
            "tws=%u manual=%u access=%u",
            report_level,
            pair_status,
            s_pair_status_send_count,
            PAIR_NOTIFY_REPEAT_COUNT,
            pair_success_status,
            enter_pair_status,
            tws_connected,
            ntt_manual_pairing_mode,
            (uint8_t)access_mode);
    }
    else
    {
        DBGPRINT(
            "[BOX_BAT] Skip pair=%u, "
            "already sent %u times, "
            "manual=%u access=%u",
            pair_status,
            s_pair_status_send_count,
            ntt_manual_pairing_mode,
            (uint8_t)access_mode);
    }

    DBGPRINT(
        "[NTT_PAIR_STATE] ui=%d discover=%d "
        "manual=%d user_manual=%d access=%d",
        app_ui_in_pairing_mode(),
        get_er_discover_connectable_status(),
        ntt_manual_pairing_mode,
        ntt_user_manual_pairing_request,
        app_bt_get_curr_access_mode());
}

static void ntt_ota_reboot_flag_init(void)
{
    uint32_t bootmode = hal_sw_bootmode_get();
    g_ntt_ota_reboot_boot = ((bootmode & HAL_SW_BOOTMODE_ENTER_HIDE_BOOT) != 0);
    g_ntt_ota_reboot_checked = true;
    g_ntt_ota_mobile_reconnect_pending = g_ntt_ota_reboot_boot;
    g_ntt_ota_mobile_reconnect_start_tick = hal_sys_timer_get();
    DBGPRINT("[NTT_OTA_BOOT] bootmode=0x%08X ota_reboot=%d",bootmode,g_ntt_ota_reboot_boot);
}

static bool g_ntt_power_key_boot = false;

static void ntt_poweron_reason_init(void)
{
    enum PMU_BOOT_CAUSE_T cause = pmu_boot_cause_get();
    g_ntt_power_key_boot = (cause == PMU_BOOT_CAUSE_POWER_KEY);
    DBGPRINT("[NTT_PWR_BOOT] cause=0x%04X power_key=%d",cause,g_ntt_power_key_boot);
    if (g_ntt_power_key_boot == 1)
    {
        pmu_ntt_case_closed_latch_set(false);
    }
}

static volatile bool g_ntt_1wire_active = false;
static volatile uint32_t g_ntt_1wire_last_rx_time = 0;

#ifdef IBRT
/* Only the existing UART idle callback can qualify an idle observation.
 * A CRC-valid case frame clears it, even if the command is a duplicate.
 * This state affects APP battery filtering only. */
static volatile bool s_ntt_bat_uart_idle_seen = false;

void ntt_app_battery_case_contact_check(void)
{
    if (!wiredUartInitFlag)
        return;

    /* Live PMU input is positive contact evidence, independent of the
     * app's latched charging mode and the UI reconnect state. */
    if (pmu_charger_get_status() == PMU_CHARGER_PLUGIN)
    {
        ntt_app_battery_local_case_confirm(true);
        return;
    }

    if (ntt_app_battery_local_filter_enabled())
        return;

    if (!s_ntt_bat_uart_idle_seen || g_ntt_1wire_active ||
        pmu_ntt_case_closed_latch_get() ||
        app_battery_is_charging() ||
        ntt_case_state_get_local() != NTT_CASE_STATE_OUT_CASE)
        return;

    const uint32_t last_rx = g_ntt_1wire_last_rx_time;
    if (last_rx != 0 &&
        TICKS_TO_MS(hal_sys_timer_get() - last_rx) < UART_IDLE_TIMEOUT_MS)
        return;

    /* RSSI/OUT_CASE and charger=0 are not sufficient. The existing UART
     * idle interval plus both electrical inputs absent are required.
     * Read failure, VIN present, OVP or short do not qualify removal. */
    const uint8_t sts2 = icp1205_get_chrg_sts2();
    if (sts2 == 0xFF ||
        (sts2 & (CHRGSTS2_VIN_STS | CHRGSTS2_VIN_OVP_STS | CHRGSTS2_SHORT_STS)))
    {
        DBGPRINT("[NTT_BAT_CONTACT] keep filter OFF STS2=0x%02X", sts2);
        return;
    }

    /* Recheck after I2C: a case frame or charger event may have arrived. */
    if (!s_ntt_bat_uart_idle_seen || g_ntt_1wire_active ||
        g_ntt_1wire_last_rx_time != last_rx ||
        pmu_charger_get_status() != PMU_CHARGER_PLUGOUT ||
        pmu_ntt_case_closed_latch_get() ||
        app_battery_is_charging() ||
        ntt_case_state_get_local() != NTT_CASE_STATE_OUT_CASE)
        return;

    DBGPRINT("[NTT_BAT_CONTACT] OUT evidence UART_IDLE=1 PMU=PLUGOUT STS2=0x%02X", sts2);
    ntt_app_battery_local_case_confirm(false);
}
#endif

extern "C" bool ntt_1wire_is_active(void)
{
    return g_ntt_1wire_active;
}

void wired_uart_communication_modual_init(void);

extern "C" void ntt_dut_1wire_init(void)
{
    DBGPRINT("[DUT] Initialize 1-Wire RX app_factorymode_get(%d)", app_factorymode_get());
    wired_uart_communication_modual_init();
    DBGPRINT("[DUT] 1-Wire RX Ready");
}

/* Real peer address validity is independent of the runtime Freeman/TWS role. */
static bool ntt_dtm_peer_address_valid(const uint8_t *peer, const uint8_t *local)
{
    static const uint8_t empty[6] = {0};
    static const uint8_t erased[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    return peer && local && memcmp(peer, empty, 6) &&
           memcmp(peer, erased, 6) && memcmp(peer, local, 6);
}

/* -1: NV unavailable (do not automatically enable manufacturing mode).
 *  0: unbound; 1: valid peer. Use factory local address, not shared TWS address.
 */
int ntt_dtm_nv_peer_state(bool report)
{
    struct nvrecord_env_t *env = NULL;
    const uint8_t *local = factory_section_get_bt_address();
    if (!local)
        local = (const uint8_t *)bt_get_local_address();
    if (nv_record_env_get(&env) != 0 || !env || !local)
    {
        DBGPRINT("[NTT_BOOT][FIX2] NV/local unavailable -> skip auto DTM");
        return -1;
    }
    const uint8_t *peer = env->ibrt_mode.record.bdAddr.address;
    bool valid = ntt_dtm_peer_address_valid(peer, local);
    if (report)
    {
        DBGPRINT("[NTT_BOOT][FIX2] NV peer valid=%d", valid);
        REL_TRACE_NOCRLF(0, "[NTT_BOOT][FIX2] local: ");
        DUMP8("%02X ", local, 6);
        REL_TRACE_NOCRLF(0, "[NTT_BOOT][FIX2] NV peer: ");
        DUMP8("%02X ", peer, 6);
    }
    return valid ? 1 : 0;
}

/* DTM-only recovery: retain Fix1 watchdog for asynchronous Freeman transition
 * and SDK pairing timeout. Never clear NV records from the timer.
 */
static osTimerId s_ntt_dtm_pair_timer = NULL;
static uint8_t s_ntt_dtm_freeman_wait_checks = 0;
static uint8_t s_ntt_dtm_freeman_retries = 0;
static bool s_ntt_dtm_ready_reported = false;

/* The SDK pairing wrapper injects CASE_OPEN before FREE_MAN_MODE.
 * For an unbound unit, use the same direct event as the SDK free_man_test.
 * Keep the existing wrapper for explicitly requested DTM on bound units.
 */
static void ntt_dtm_request_freeman(void)
{
    if (ntt_dtm_nv_peer_state(false) == 0)
    {
        DBGPRINT("[NTT_DTM_PAIR][FIX4] direct FREE_MAN_MODE, no CASE_OPEN");
        app_ibrt_if_event_entry(APP_UI_EV_FREE_MAN_MODE);
    }
    else
    {
        app_ibrt_if_enter_freeman_pairing();
    }
}

static void ntt_dtm_pair_check(void const *arg)
{
    (void)arg;
    if (!ntt_dut_speech_tx_1mic_ns_bypass_get())
    {
        osTimerStop(s_ntt_dtm_pair_timer);
        DBGPRINT("[NTT_DTM_PAIR] recovery stopped");
        return;
    }

    if (bts_tws_if_is_tws_link_connected() || app_bt_ibrt_has_mobile_link_connected())
        return;

    /* Keep the unconnected DTM unit awake even during the asynchronous entry. */
    app_bt_reset_delay_power_off();
    if (!app_ibrt_if_is_in_freeman_mode())
    {
        if (!bts_tws_if_is_tws_link_connecting() &&
            ++s_ntt_dtm_freeman_wait_checks >= 3 && s_ntt_dtm_freeman_retries < 3)
        {
            s_ntt_dtm_freeman_wait_checks = 0;
            ++s_ntt_dtm_freeman_retries;
            DBGPRINT("[NTT_DTM_PAIR][FIX4] retry Freeman=%d", s_ntt_dtm_freeman_retries);
            ntt_dtm_request_freeman();
        }
        return;
    }
    s_ntt_dtm_freeman_wait_checks = 0;

    /* Recover pairing after SDK timeout, without another CASE_OPEN. */
    if (!app_ui_in_pairing_mode())
    {
        DBGPRINT("[NTT_DTM_PAIR] recover UI pairing");
        ntt_manual_pairing_mode = true;
        enable_pair_status(1);
        set_pair_status(0);
        set_er_discover_connectable_status(1);
        app_ui_enter_pairing_mode(IBRT_UI_DISABLE_BT_SCAN_TIMEOUT, false);
    }

    if (app_bt_get_curr_access_mode() != BTIF_BAM_GENERAL_ACCESSIBLE)
    {
        set_er_discover_connectable_status(1);
        DBGPRINT("[NTT_DTM_PAIR] request access=0x03");
        app_bt_set_access_mode(BTIF_BAM_GENERAL_ACCESSIBLE);
    }
    else if (app_ui_in_pairing_mode() && !s_ntt_dtm_ready_reported)
    {
        s_ntt_dtm_ready_reported = true;
        DBGPRINT("[NTT_DTM_PAIR][FIX4] READY freeman=1 ui=1 access=3");
    }
}
osTimerDef(NTT_DTM_PAIR_CHECK, ntt_dtm_pair_check);

extern "C" void dtm_enter_pairing_mode(void)
{
    bool tws_connected;
    uint8_t ui_role;
    uint8_t freeman_mode;

    tws_connected = bts_tws_if_is_tws_link_connected();

    ui_role = app_ibrt_if_get_ui_role();

    freeman_mode = app_ibrt_if_is_in_freeman_mode();

    DBGPRINT(
        "[NTT_DTM_PAIR] enter request ear=%d tws=%d role=%d freeman=%d ui_pairing=%d",
        isRightEarbuds,
        tws_connected,
        ui_role,
        freeman_mode,
        app_ui_in_pairing_mode());

    enable_pair_status(1);

    ntt_first_no_mobile_pair_mode = false;
    ntt_manual_pairing_mode = true;
    ntt_user_manual_pairing_request = false;

    /*
     * Delete phone pairing records only.
     * Do not rebuild all NV records here.
     */
    wired_uart_remove_all_phone_paired_list();

    /*
     * Enter the official BES single-ear pairing mode.
     * The Freeman state machine handles the TWS transition.
     */
    s_ntt_dtm_freeman_wait_checks = 0;
    s_ntt_dtm_freeman_retries = 0;
    s_ntt_dtm_ready_reported = false;
    set_pair_status(0);
    set_er_discover_connectable_status(1);
    ntt_dtm_request_freeman();
    if (s_ntt_dtm_pair_timer == NULL)
        s_ntt_dtm_pair_timer = osTimerCreate(osTimer(NTT_DTM_PAIR_CHECK), osTimerPeriodic, NULL);

    if (s_ntt_dtm_pair_timer == NULL ||
        osTimerStart(s_ntt_dtm_pair_timer, 1000) != osOK)
        DBGPRINT("[NTT_DTM_PAIR] recovery timer start failed");

    app_bt_reset_delay_power_off();
    wired_uart_get_battery_level();

    DBGPRINT(
        "[NTT_DTM_PAIR] freeman requested ear=%d tws=%d role=%d freeman=%d ui_pairing=%d discover=%d",
        isRightEarbuds,
        bts_tws_if_is_tws_link_connected(),
        app_ibrt_if_get_ui_role(),
        app_ibrt_if_is_in_freeman_mode(),
        app_ui_in_pairing_mode(),
        get_er_discover_connectable_status());
}

void ntt_dtm_boot_enter(void)
{
    ntt_dut_speech_tx_1mic_ns_bypass_set(1);
    DBGPRINT("[NTT_DTM_PAIR][FIX4] AUTO DTM, TX 1Mic NS -> BYPASS");
    dtm_enter_pairing_mode();
}

extern "C" void ntt_mobile_pairing_mode_exit(bool pairing_success)
{
    if (!ntt_dut_speech_tx_1mic_ns_bypass_get())
    {
        DBGPRINT("[NTT_PAIR] exit pair mode reason_success=%d before discover=%d access=%d",
            pairing_success,
            get_er_discover_connectable_status(),
            app_bt_get_curr_access_mode());

        /*
         * Pairing flow has ended.
         */
        enable_pair_status(0);

        /*
         * Charging-case protocol:
         *
         * 1 = pairing finished -> LED OFF
         *
         * Applies to:
         *   - mobile pairing success
         *   - pairing timeout
         *   - OUT_CASE
         *
         * TWS-flow temporary exit is filtered in
         * app_ibrt_customif_pairing_mode_exit()
         * and will NOT reach here.
         */
        set_pair_status(1);

        ntt_first_no_mobile_pair_mode = false;
        ntt_manual_pairing_mode = false;
        ntt_user_manual_pairing_request = false;
        set_er_discover_connectable_status(0);
        app_bt_set_access_mode(BTIF_BAM_CONNECTABLE_ONLY);

        DBGPRINT("[NTT_PAIR] exit done reason_success=%d pair_status=%d discover=%d access=%d",
            pairing_success,
            get_pair_status(),
            get_er_discover_connectable_status(),
            app_bt_get_curr_access_mode());

        /*
         * Immediately notify charging case.
         */
        wired_uart_get_battery_level();
    }
}

extern "C" void wired_uart_mobile_connected_get_box_battery(void)
{
    set_pair_status(1);

    DBGPRINT("[PHONE_CONNECTED][BOX_BAT] read case battery");

    wired_uart_get_battery_level();
}

static void wired_uart_get_ear_addr_handle(void)
{
   DBGPRINT("%s.", __func__);
   uint8_t *bt_local_addr = NULL;
   uint8_t buff[9] = {0};
   buff[0] = 0x55;
   buff[1] = 0xAA;
   bt_local_addr = (uint8_t *)bt_get_local_address();
   isRightEarbuds = bt_local_addr[0]&0x01?RIGHT_BUDS:LEFT_BUDS;
   memcpy(&buff[2], bt_local_addr, 6);
   REL_TRACE_NOCRLF(0, "GetLocalBtAddress: ");
   DUMP8("%02X ", bt_local_addr, 6);
   buff[8] = crc8(buff,8);
   communication_send_buf(buff, 9);
}

static void wired_uart_send_cmd_ack_ok(void)
{
   DBGPRINT("%s.", __func__);
   uint8_t buff[5] = {0};
   buff[0] = 0x55;
   buff[1] = 0xAA;
   buff[2] = 'O';
   buff[3] = 'K';
   buff[4] = crc8(buff,4);
   communication_send_buf(buff, 5);
}

/* Do not reset on repeated binding requests for an already active NV peer.
 * If the ACK failed after NV update, keep the pending restart until a retry succeeds.
 */
static bool s_ntt_peer_reboot_pending = false;

static void wired_uart_set_peer_address(uint8_t *data, uint8_t len)
{
    const uint32_t start = hal_sys_timer_get();
    const uint8_t *local = factory_section_get_bt_address();
    if (!local)
        local = (const uint8_t *)bt_get_local_address();

    if (!data || len < 6 || !ntt_dtm_peer_address_valid(data, local) ||
        local[5] != data[5] || local[4] != data[4] || local[3] != data[3])
    {
        DBGPRINT("[NTT_PEER][FIX3] invalid peer address");
        return;
    }

    bt_bdaddr_t peerAddress;
    memcpy(peerAddress.address, data, 6);
    const uint32_t role = (data[0] & 0x01) ? IBRT_SLAVE : IBRT_MASTER;
    struct nvrecord_env_t *env = NULL;
    bool same = nv_record_env_get(&env) == 0 && env &&
                env->ibrt_mode.mode == role &&
                memcmp(env->ibrt_mode.record.bdAddr.address, data, 6) == 0;

    if (!same)
    {
        nv_record_update_ibrt_info(role, &peerAddress);
        env = NULL;
        if (nv_record_env_get(&env) != 0 || !env ||
            env->ibrt_mode.mode != role ||
            memcmp(env->ibrt_mode.record.bdAddr.address, data, 6) != 0)
        {
            DBGPRINT("[NTT_PEER][FIX3] NV verify failed, no ACK/reset");
            return;
        }
        s_ntt_peer_reboot_pending = true;
    }

    if (ntt_dut_speech_tx_1mic_ns_bypass_get())
        s_ntt_peer_reboot_pending = true;

    /* Match original MP reply format, before the blocking Flash flush. */
    uint8_t ack[5] = {0x55, 0xAA, 'O', 'K', 0};
    ack[4] = crc8(ack, 4);
    DBGPRINT("[NTT_PEER][FIX3] ACK queue same=%d pending=%d elapsed=%u ms",
             same, s_ntt_peer_reboot_pending, TICKS_TO_MS(hal_sys_timer_get() - start));
    int ret = communication_send_buf_wait(ack, sizeof(ack), 150);
    DBGPRINT("[NTT_PEER][FIX3] ACK TX done ret=%d elapsed=%u ms",
             ret, TICKS_TO_MS(hal_sys_timer_get() - start));

    /* Flush even if TX failed; don't reboot until the case can retry the ACK. */
    if (s_ntt_peer_reboot_pending)
        nv_record_flash_flush();

    if (ret != 0)
    {
        DBGPRINT("[NTT_PEER][FIX3] ACK not confirmed, keep UART for retry");
        return;
    }

    if (!s_ntt_peer_reboot_pending)
    {
        DBGPRINT("[NTT_PEER][FIX3] same peer ACK, no reset");
        return;
    }

    DBGPRINT("[NTT_PEER][FIX3] ACK sent and NV flushed -> reboot normal");
    if (s_ntt_dtm_pair_timer)
        osTimerStop(s_ntt_dtm_pair_timer);
    ntt_dut_speech_tx_1mic_ns_bypass_set(0);
    osDelay(30);
    communication_stop();
    osDelay(30);
    (void)app_reset();
}

static void wired_uart_remove_all_phone_paired_list(void)
{
    bt_status_t retStatus;
    btif_device_record_t record;
    ibrt_ctrl_t *p_ibrt_ctrl = app_tws_ibrt_get_bt_ctrl_ctx();
    int paired_dev_count = nv_record_get_paired_dev_count();
    uint8_t empty_addr[BTIF_BD_ADDR_SIZE] = {0};

    DBGPRINT("%s.", __func__);

    if (p_ibrt_ctrl == NULL)
    {
        DBGPRINT("[PAIR_CLR] ibrt ctrl is NULL");
        return;
    }

    DBGPRINT("Master addr:");
    DUMP8("%02x ", p_ibrt_ctrl->local_addr.address, BTIF_BD_ADDR_SIZE);

    DBGPRINT("Slave addr:");
    DUMP8("%02x ", p_ibrt_ctrl->peer_addr.address, BTIF_BD_ADDR_SIZE);

    for (int32_t index = paired_dev_count - 1; index >= 0; index--)
    {
        retStatus = nv_record_enum_dev_records(index, &record);
        if (BT_STS_SUCCESS != retStatus)
        {
            DBGPRINT("[PAIR_CLR] enum index=%d failed ret=%d", index, retStatus);
            continue;
        }

        DBGPRINT("[PAIR_CLR] check index=%d:", index);
        DUMP8("%02x ", record.bdAddr.address, BTIF_BD_ADDR_SIZE);

        if (!memcmp(record.bdAddr.address, p_ibrt_ctrl->local_addr.address, BTIF_BD_ADDR_SIZE) ||
            !memcmp(record.bdAddr.address, p_ibrt_ctrl->peer_addr.address, BTIF_BD_ADDR_SIZE) ||
            !memcmp(record.bdAddr.address, empty_addr, BTIF_BD_ADDR_SIZE))
        {
            DBGPRINT("[PAIR_CLR] skip TWS/local/empty record");
            continue;
        }

        DBGPRINT("[PAIR_CLR] delete phone record index=%d", index);
        nv_record_ddbrec_delete(&record.bdAddr);
    }

    nv_record_flash_flush();
}

static void wired_uart_factory_reset_app_nv(void)
{
    struct nvrecord_env_t *nvrecord_env = NULL;

    static const uint8_t default_action[] =
    {
        0x10, 0x11, 0x12, 0x13, 0x14,
        0x20, 0x21, 0x22, 0x23, 0x24,
        0x50, 0x51, 0x52, 0x53, 0x54,
        0x60, 0x61, 0x62, 0x63, 0x64,
    };

    static const uint8_t default_func[] =
    {
        0x03, 0x04, 0x05, 0x07, 0x0A,  // Left Hold 2s -> EQ6 Toggle
        0x03, 0x04, 0x05, 0x06, 0x0A,  // Right Hold 2s -> EQ6 Toggle
        0x01, 0x02, 0x00, 0x07, 0x00,
        0x01, 0x02, 0x00, 0x06, 0x00,
    };

    nv_record_env_get(&nvrecord_env);

    if (nvrecord_env == NULL)
    {
        DBGPRINT("[FACTORY_RESET] app nv env null");
        return;
    }

    nvrecord_env->eq_index_data = 0;
    nvrecord_env->key_map_number = sizeof(default_action);

    for (uint8_t i = 0; i < sizeof(default_action); i++)
    {
        nvrecord_env->key_map_action[i] = default_action[i];
        nvrecord_env->key_map_func[i] = default_func[i];
    }

    nv_record_env_set(nvrecord_env);

    DBGPRINT("[FACTORY_RESET] EQ index reset to 0");
    DBGPRINT("[FACTORY_RESET] key mapping reset count=%d", nvrecord_env->key_map_number);
}

#define BOX_BATTERY_INVALID 0xFF

static uint8_t box_battery_nv_cache = BOX_BATTERY_INVALID;
static bool box_battery_nv_loaded = false;

static void box_battery_nv_load(void)
{
    struct nvrecord_env_t *nvrecord_env = NULL;

    if (box_battery_nv_loaded)
    {
        return;
    }

    nv_record_env_get(&nvrecord_env);

    if (nvrecord_env == NULL)
    {
        box_battery_nv_cache = BOX_BATTERY_INVALID;
        box_battery_nv_loaded = true;
        return;
    }

    box_battery_nv_cache = nvrecord_env->chargerBoxBattery;

    boxChargerStatus.boxChargerBattery = box_battery_nv_cache;
    box_battery_cache_valid = (box_battery_nv_cache <= 100);

    box_battery_nv_loaded = true;
}

static void box_battery_nv_save(uint8_t box_battery)
{
    struct nvrecord_env_t *nvrecord_env = NULL;

    if (box_battery > 100)
    {
        return;
    }

    box_battery_nv_load();

    if (box_battery_nv_cache == box_battery)
    {
        return;
    }

    nv_record_env_get(&nvrecord_env);

    if (nvrecord_env == NULL)
    {
        DBGPRINT("[BOX_BAT][NV_ERR] env null");
        return;
    }

    nvrecord_env->chargerBoxBattery = box_battery;
    nv_record_env_set(nvrecord_env);
    nv_record_flash_flush();

    box_battery_nv_cache = box_battery;
    box_battery_cache_valid = true;
}

static uint8_t box_battery_nv_get(void)
{
    box_battery_nv_load();

    return box_battery_nv_cache;
}

extern "C" void aiwang_box_battery_update_from_tws(uint8_t box_battery)
{
    if (box_battery > 100)
    {
        DBGPRINT(
            "[BOX_BAT][TWS_UPDATE] invalid box=%u",
            box_battery);
        return;
    }

    uint8_t old_box = boxChargerStatus.boxChargerBattery;

    /*
     * Peer has just received fresh battery data directly
     * from the charging case.
     *
     * Make it the local canonical CASE battery so that
     * getBoxChargerBattery(), BLE 0x31 and 0x32 all use
     * the latest value.
     */
    boxChargerStatus.getBatteryOK = true;
    boxChargerStatus.boxChargerBattery = box_battery;
    box_battery_cache_valid = true;

    /*
     * Keep NV cache consistent as well.
     * box_battery_nv_save() already avoids unnecessary
     * writes when the value has not changed.
     */
    box_battery_nv_save(box_battery);

    DBGPRINT(
        "[BOX_BAT][TWS_UPDATE] CASE %u -> %u",
        old_box,
        box_battery);
}

uint8_t getBoxChargerBattery(void)
{
    uint8_t tws_box_battery = 0xFF;
    uint8_t nv_box_battery = 0xFF;

    if (box_battery_cache_valid &&
        boxChargerStatus.boxChargerBattery <= 100)
    {
        return boxChargerStatus.boxChargerBattery;
    }

    nv_box_battery = box_battery_nv_get();
    if (nv_box_battery <= 100)
    {
        return nv_box_battery;
    }

    tws_box_battery = app_ibrt_customif_get_tws_peer_box_battery_level();
    if (tws_box_battery <= 100)
    {
        return tws_box_battery;
    }

    return 0xFF;
}

bool  aiWangIsNeedOpenEarBuds(void)
{
    return boxChargerStatus.needOpenEarbuds;
}

uint8_t getPeerBattery(void)
{
    uint8_t twsPeerBattery = app_ibrt_customif_get_tws_peer_battery_level();

    if (twsPeerBattery <= 100)
    {
        DBGPRINT("[BAT] getPeerBattery from TWS sync peer=%d",
                 twsPeerBattery);

        return twsPeerBattery;
    }

    DBGPRINT("[BAT] getPeerBattery TWS invalid=%d", twsPeerBattery);

    return 0xFF;
}

void aiwang_box_battery_update_enable(bool enable)
{
    box_battery_update_enable = enable;
}
#if 0
static uint8_t box_ear_level_to_percent(uint8_t level)
{
    /*
     * Charging case earbud battery protocol:
     *
     * 0 = 10%
     * 1 = 20%
     * 2 = 30%
     * ...
     * 8 = 90%
     * 9 = 100%
     *
     * 如果充電盒定義 0 代表 0%，請改成另一種換算方式。
     */
    if (level > 9)
    {
        return 0xFF;
    }

    return (uint8_t)((level + 1) * 10);
}
#endif
static void wired_uart_get_box_battery(uint8_t *data, uint8_t len)
{
    uint8_t box_battery;
    //uint8_t left_level;
    //uint8_t right_level;
    //uint8_t left_percent;
    //uint8_t right_percent;

    if ((data == NULL) || (len < 3))
    {
        DBGPRINT("[BOX_BAT][ERROR] invalid data=%p len=%u",data,len);
        return;
    }

    /*
     * UART payload:
     *
     * data[0] = Charging case battery, range 0~100%
     * data[1] = Left ear battery level, range 0~9
     * data[2] = Right ear battery level, range 0~9
     */
    box_battery = data[0];
    //left_level  = data[1];
    //right_level = data[2];

    DBGPRINT("[BOX_BAT][UART_RAW] CASE=%u",box_battery);

    /*
     * Validate protocol ranges.
     */
    if (box_battery > 100)
    {
        DBGPRINT("[BOX_BAT][INVALID] CASE=%u ",box_battery);
        return;
    }

    //left_percent  = box_ear_level_to_percent(left_level);
    //right_percent = box_ear_level_to_percent(right_level);

    /*
     * CMD_SEND_BOX_BATTERY_LEVEL is fresh data from the charging case.
     * Always update the RAM cache after validation.
     *
     * Do not block this update using:
     *     !box_battery_update_enable && box_battery_cache_valid
     */
    boxChargerStatus.getBatteryOK        = true;
    boxChargerStatus.boxChargerBattery   = box_battery;
    /*
    * NTT:
    * Charging case L/R battery values are only for debug/reference.
    * Do NOT overwrite earbud battery values here.
    *
    * Earbud L/R battery source:
    *   LOCAL = app_battery_current_level()
    *   PEER  = TWS battery sync
    */
    // boxChargerStatus.leftEarBudsBattery  = left_percent;
    // boxChargerStatus.rightEarBudsBattery = right_percent;
    box_battery_cache_valid = true;

    /*
     * Only CASE battery is currently stored in NV.
     */
    box_battery_nv_save(box_battery);

    DBGPRINT("[BOX_BAT][CASE_REPORT][%s] CASE=%u%% ",isRightEarbuds == RIGHT_BUDS ?
            "RIGHT_EAR_FW" : "LEFT_EAR_FW",box_battery);

#if defined(IBRT)
    {
        bool tws_connected =
            bts_tws_if_is_tws_link_connected();

        DBGPRINT(
            "[BOX_BAT][TWS] connected=%u",
            tws_connected);
    }
#endif
}

uint8_t aiWang_get_profile_conn_num(void)
{
    uint8_t conn_cnt = 0;
    if(app_bt_get_device(BT_DEVICE_ID_1)->profile_mgr.profile_connected)
        conn_cnt ++;
    if(app_bt_get_device(BT_DEVICE_ID_2)->profile_mgr.profile_connected)
        conn_cnt ++;
    DBGPRINT("%s, conn_cnt = %d", __func__, conn_cnt);

    return conn_cnt;
}

void wired_uart_enter_pairmode(void)
{
	DBGPRINT("%s tws connect %d", __func__, bts_tws_if_is_tws_link_connected());
    if(bts_tws_if_is_tws_link_connected())
    {
        if(TWS_UI_MASTER == app_ibrt_if_get_ui_role())
        {
            app_ibrt_if_enter_pairing_after_tws_connected();
        }
    }
    else
    {
        app_ui_enter_pairing_mode(IBRT_UI_DISABLE_BT_SCAN_TIMEOUT, false);
    }
}

void disconnected_device(bool all_device_flag, uint8_t device_id)
{
	DBGPRINT("%s, %d, %d", __func__, all_device_flag, device_id);
    struct BT_DEVICE_T *curr_device = NULL;
    if(all_device_flag)
    {
        for (int i = 0; i < BT_DEVICE_NUM; ++i)
        {
            curr_device = app_bt_get_device(i);
            if (curr_device->acl_is_connected)
            {
                bts_bt_sink_conn_disconnect_connection(app_bt_get_remote_dev_by_handle(curr_device->acl_conn_hdl));
            }
        }
    }
    else
    {
        curr_device = app_bt_get_device(device_id);
        if (curr_device->acl_is_connected)
        {
            bts_bt_sink_conn_disconnect_connection(app_bt_get_remote_dev_by_handle(curr_device->acl_conn_hdl));
        }
    }
}

/**
 * @brief 進入新手機配對前，若目前已有兩支手機連線，
 *        保留第一支手機，只斷開第二支手機。
 *
 * @return true  已觸發第二支手機斷線
 * @return false 未滿兩支手機，沒有執行斷線
 */
bool aiWang_disconnect_second_phone_for_pairing(void)
{
    struct BT_DEVICE_T *device0 = app_bt_get_device(0);
    struct BT_DEVICE_T *device1 = app_bt_get_device(1);

    bool device0_connected =
        (device0 != NULL) && device0->acl_is_connected;

    bool device1_connected =
        (device1 != NULL) && device1->acl_is_connected;

    DBGPRINT("[PAIR] phone0=%d phone1=%d",
             device0_connected,
             device1_connected);

    /*
     * 只有兩個手機槽都存在 ACL 連線時，
     * 才斷開第二支手機 device_id = 1。
     */
    if (device0_connected && device1_connected)
    {
        /*
         * TWS 已連線時，只由 MASTER 執行手機斷線。
         * 避免左右耳同時對手機連線進行操作。
         */
        if (bts_tws_if_is_tws_link_connected())
        {
            if (TWS_UI_MASTER != app_ibrt_if_get_ui_role())
            {
                DBGPRINT("[PAIR] skip disconnect: this earbud is not TWS master");
                return false;
            }
        }

        DBGPRINT("[PAIR] disconnect second phone, device_id=1");

        app_bt_disconnect_link_by_id(1);

        return true;
    }

    DBGPRINT("[PAIR] less than two phones connected, no disconnect");

    return false;
}

void aiWang_disconnet_phone_enter_pairmode(void)
{
    uint8_t conn_devices = aiWang_get_profile_conn_num();
    DBGPRINT("%s, %d", __func__, conn_devices);
    if(conn_devices > 0)
    {
        if(bts_tws_if_is_tws_link_connected())
        {
            if(TWS_UI_MASTER == app_ibrt_if_get_ui_role())
            {
            	disconnected_device(true, BT_DEVICE_NUM);
            }
        }
        else
        {
        	disconnected_device(true, BT_DEVICE_NUM);
        }
    }
    else
    {
        if(app_bt_get_curr_access_mode() != BTIF_BAM_GENERAL_ACCESSIBLE)
        {
        	wired_uart_enter_pairmode();
        }
    }
}


extern bt_status_t LinkDisconnectDirectly(bool PowerOffFlag);
void aiWang_remove_all_paired_list(void)
{
    bt_status_t            retStatus;
    btif_device_record_t   record;
    ibrt_ctrl_t *p_ibrt_ctrl = app_tws_ibrt_get_bt_ctrl_ctx();
    int                    paired_dev_count = nv_record_get_paired_dev_count();

    DBGPRINT("%s", __func__);
    DBGPRINT("Master addr:");
    DUMP8("%02x ",p_ibrt_ctrl->local_addr.address, BTIF_BD_ADDR_SIZE);
    DBGPRINT("Slave addr:");
    DUMP8("%02x ",p_ibrt_ctrl->peer_addr.address, BTIF_BD_ADDR_SIZE);

    ota_disconnect();
    bes_ble_gap_disconnect_all();

    LinkDisconnectDirectly(true);

    for (int32_t index = paired_dev_count - 1; index >= 0; index--)
    {
        retStatus = nv_record_enum_dev_records(index, &record);
        if (BT_STS_SUCCESS == retStatus)
        {
        	DBGPRINT("The index %d of nv records:", index);
            DUMP8("%02x ", record.bdAddr.address, BTIF_BD_ADDR_SIZE);
            //if (memcmp(record.bdAddr.address, p_ibrt_ctrl->local_addr.address, BTIF_BD_ADDR_SIZE) &&
            //    memcmp(record.bdAddr.address, p_ibrt_ctrl->peer_addr.address, BTIF_BD_ADDR_SIZE)&&
            //    memcmp(record.bdAddr.address, address_compare, BTIF_BD_ADDR_SIZE))
            {
            	nv_record_ddbrec_delete(&record.bdAddr);
            }
        }
    }
    app_ibrt_if_config_keeper_clear();
    memset(p_ibrt_ctrl->local_addr.address, 0, BTIF_BD_ADDR_SIZE);
    memset(p_ibrt_ctrl->peer_addr.address, 0, BTIF_BD_ADDR_SIZE);
    nv_record_flash_flush();
}

bool aiWangBoxIsUsed(void)
{
	return boxChargerStatus.boxIsOpen;
}

static bool g_ntt_case_poweroff_received = false;

/* Only an explicit, valid UART 0x07 authorizes in-case opening reconnect. */
static bool g_ntt_case_open_reconnect_authorized = false;

extern "C" bool ntt_case_open_reconnect_authorized(void)
{
    return g_ntt_case_open_reconnect_authorized;
}


static void wired_uart_communication_cmd_handle_process(uint8_t *uart_cmd_dat, uint8_t uart_dat_len)
{
    DBGPRINT("%s", __func__);
    uint8_t cmd_event = 0xff;
    uint16_t crc_dat = 0;
    uint8_t  operateLeftOrRight = 0xFF;
    if(uart_dat_len >= 4 && (0x55 == uart_cmd_dat[0]) && (0xAA == uart_cmd_dat[1]))
    {
        cmd_event = uart_cmd_dat[2];
        crc_dat = crc_dat | uart_cmd_dat[uart_dat_len-1];

        uint8_t *bt_local_addr = NULL;
        bt_local_addr = (uint8_t *)bt_get_local_address();
        if( 0xFF == isRightEarbuds) {
            isRightEarbuds = bt_local_addr[0]&0x01? RIGHT_BUDS:LEFT_BUDS;
        }
        if(0x41 == uart_cmd_dat[3]) operateLeftOrRight = LEFT_BUDS;
        if(0x42 == uart_cmd_dat[3]) operateLeftOrRight = RIGHT_BUDS;
        //DBGPRINT("%s crc dat 0x%04x %s", __func__, crc_dat, isRightEarbuds?"Right":"Left");
        if(crc_dat == crc8(uart_cmd_dat, uart_dat_len-1))
        {
        	//DBGPRINT("%s crc8 OK %s", __func__, isRightEarbuds?"Right":"Left");
        }
        else
        {
        	printf("%s crc8  fail", __func__);
            return;
        }
    }
    else
    {
    	printf("%s data two short", __func__);
        return;
    }

#ifdef IBRT
    /* A CRC-valid case frame proves electrical contact, including OPEN
     * 0x07, EAR_PUTIN 0x11 and repeated battery/handshake frames. */
    s_ntt_bat_uart_idle_seen = false;
    ntt_app_battery_local_case_confirm(true);
#endif

	// 重置空闲定时器
	if (uart_idle_timer_id != NULL) {
		set_er_inbox_status(1);
        ntt_audio_output_mute_refresh();
		osTimerStop(uart_idle_timer_id);
		osTimerStart(uart_idle_timer_id, UART_IDLE_TIMEOUT_MS);
		DBGPRINT("UART idle timer reset\n");
	}
	else{
		uart_idle_detection_init();
	}
		

    static uint8_t s_last_cmd_event = 0xFF;

    if (s_last_cmd_event != cmd_event)
    {
        DBGPRINT("wiredUart cmd_event=0x%02X", cmd_event);
        s_last_cmd_event = cmd_event;
        ntt_case_state_sync_local_update(NTT_CASE_STATE_IN_CASE);
    }

    bool factory_mode = app_factorymode_get();
    //DBGPRINT("[DUT][1WIRE] RX CMD=0x%02X, factory_mode=%d",cmd_event, factory_mode);

    if (factory_mode && cmd_event != CMD_SET_EARBUD_SHIP_MOD)
    {
        //DBGPRINT("[DUT][1WIRE] Ignore CMD=0x%02X", cmd_event);
        return;
    }

	uart_rx_handle_data_count = 0;
	
    switch(cmd_event)
    {
    case CMD_HANDSHAKE :		  //Handshake
         {
        	 break;
         }
    case CMD_CASE_STATE:
    case CMD_GET_STATE:
        {
            /*
            * Current charging box firmware does not support real case-state query.
            * Ignore this command for now.
            */
            DBGPRINT("[CASE_STATE] ignored, box query not supported");
            break;
        }
    case CMD_GET_MAC   :  		  //Obtain the MAC address of the earphones
         {
             if (operateLeftOrRight == isRightEarbuds)
             {
            	 DBGPRINT("CMD_GET_MAC!!!");
            	 wired_uart_get_ear_addr_handle();
             }
        	 break;
         }
    case CMD_GET_EAR_POWER:               // Get headphone battery level
    {
        uint8_t local_battery = app_battery_get_percent();
        uint8_t peer_battery = getPeerBattery();

        pmu_ntt_case_closed_latch_set(false);
        DBGPRINT("[NTT_CASE_LATCH] CMD_GET_EAR_POWER -> CASE OPEN latch=0");
 		const char *charger_fw = (const char *)boxChargerStatus.boxSoftVersion;

		DBGPRINT("[NTT_CASE_LATCH] Charger FW=%s -> keep latch",charger_fw);
        /*
        * NTT:
        * Use the same precise battery percentage source as:
        *   - BLE APP 0x31
        *   - TWS battery sync
        *
        * Do not use app_battery_current_level() here,
        * otherwise UART / BLE / TWS may report different values.
        */
        if (local_battery > 100)
        {
            local_battery = 0xFF;
        }

        DBGPRINT(
            "[EAR_POWER][%s] precise LOCAL=%u PEER=%u",
            (isRightEarbuds == RIGHT_BUDS) ? "RIGHT" : "LEFT",
            local_battery,
            peer_battery);
        /*
        * 將本機電量與 TWS Peer 電量寫入正確的左右耳欄位。
        *
        * 右耳執行時：
        *   LOCAL -> rightEarBudsBattery
        *   PEER  -> leftEarBudsBattery
        *
        * 左耳執行時：
        *   LOCAL -> leftEarBudsBattery
        *   PEER  -> rightEarBudsBattery
        */
        if (isRightEarbuds == RIGHT_BUDS)
        {
            if (local_battery <= 100)
            {
                boxChargerStatus.rightEarBudsBattery = local_battery;
            }

            if (peer_battery <= 100)
            {
                boxChargerStatus.leftEarBudsBattery = peer_battery;
            }
        }
        else
        {
            if (local_battery <= 100)
            {
                boxChargerStatus.leftEarBudsBattery = local_battery;
            }

            if (peer_battery <= 100)
            {
                boxChargerStatus.rightEarBudsBattery = peer_battery;
            }
        }

        DBGPRINT(
            "[EAR_POWER][%s] LOCAL=%u PEER=%u -> L=%u R=%u CASE=%u",
            (isRightEarbuds == RIGHT_BUDS) ? "RIGHT" : "LEFT",
            local_battery,
            peer_battery,
            boxChargerStatus.leftEarBudsBattery,
            boxChargerStatus.rightEarBudsBattery,
            boxChargerStatus.boxChargerBattery);

        /*
        * 目前只有右耳保存充電盒版本。
        *
        * Frame 格式：
        * [0]      0x55
        * [1]      0xAA
        * [2]      CMD
        * [3]      Target
        * [4..N-2] Payload
        * [N-1]    CRC
        *
        * 因此實際 payload 長度為：
        * uart_dat_len - 5
        */

        uint8_t version_payload_len = 0;

        memset(boxChargerStatus.boxSoftVersion,
            0,
            sizeof(boxChargerStatus.boxSoftVersion));

        if (uart_dat_len > 5)
        {
            version_payload_len = uart_dat_len - 5;

            /*
            * boxSoftVersion 最多保存 16 bytes，
            * 最後一個 byte 保留給 '\0'。
            */
            if (version_payload_len >
                (sizeof(boxChargerStatus.boxSoftVersion) - 1))
            {
                version_payload_len =
                    sizeof(boxChargerStatus.boxSoftVersion) - 1;
            }

            memcpy(boxChargerStatus.boxSoftVersion,
                &uart_cmd_dat[4],
                version_payload_len);

            boxChargerStatus.boxSoftVersion[version_payload_len] = '\0';

            //DBGPRINT("[EAR_POWER][BOX] version=\"%s\" payload_len=%u frame_len=%u",
            //        boxChargerStatus.boxSoftVersion,
            //        version_payload_len,
            //        uart_dat_len);

            aiWangSetBoxVersion(boxChargerStatus.boxSoftVersion,
                                version_payload_len);
        }


        /*
        * 回報本機耳機電量給充電盒。
        * 此函式是 UART TX，不是讀取充電盒三組電量。
        */
        //DBGPRINT("[EAR_POWER][CALL] wired_uart_get_battery_level()");

        wired_uart_get_battery_level();

        break;
    }
    case CMD_NONE_CASE:
        {
    	    break;
        }
    case CMD_POWER_OFF:          // Headphones enter shipping / power off
        {

	        /*
	        * Check whether this POWER_OFF transaction is already active.
	        *
	        * IMPORTANT:
	        * Must check BEFORE calling ntt_case_poweroff_enable(),
	        * because that function sets pending_shutdown = true.
	        */
	        bool already_pending = ntt_charging_pwron_pending_shutdown;
	        enum APP_BATTERY_CHARGER_T charger_status = (enum APP_BATTERY_CHARGER_T)app_battery_charger_indication_open();
	        DBGPRINT("[CASE_CLOSE] charger=%s",(charger_status == APP_BATTERY_CHARGER_PLUGIN) ? "PLUGIN" : "PLUGOUT");
	        DBGPRINT("[POWER_OFF] received pending=%d", already_pending);

            if (g_ntt_case_poweroff_received)
            {
                DBGPRINT("[POWER_OFF] duplicate 0x06 ignored");
                break;
            }

            DBGPRINT("[POWER_OFF] received, wait 1.6s and check charger state");
            /*
            * Accept the first valid CMD_POWER_OFF.
            */
            g_ntt_case_poweroff_received = true;

        /*
        * Charging-case MCU explicitly confirmed CASE CLOSED.
        *
        * Pogo HIGH/LOW, charger PLUGIN/PLUGOUT and AC_IN/AC_OUT
        * must NOT clear this retention latch.
        */
        pmu_ntt_case_closed_latch_set(true);

        DBGPRINT("[NTT_CASE_LATCH] CMD_POWER_OFF -> CLOSED latch=1");

        /*
        * Update local case state.
        */
        g_case_state = 0;

        g_ntt_case_open_reconnect_authorized = false;
        boxChargerStatus.boxIsOpen = false;
        boxChargerStatus.needOpenEarbuds = false;

        app_ui_set_local_box_state(IBRT_IN_BOX_CLOSED);
        app_ui_sync_box_state(IBRT_IN_BOX_CLOSED);

        /*
        * Enable the case-close shutdown transaction.
        */
        ntt_case_poweroff_enable();

        /*
        * Report battery level to charging case.
        */
        wired_uart_get_battery_level();

        /*
        * Start shutdown timer ONLY for the first 0x06.
        *
        * First 0x06:
        *   Both earbuds IN_CASE -> 300ms
        *   Otherwise           -> 3000ms
        *
        * Duplicate 0x06:
        *   Keep existing timer.
        *
        * This also prevents duplicate 0x06 from interrupting
        * the PMU charger-ready polling timer (100ms).
        */
        if (!already_pending)
        {
            DBGPRINT("[POWER_OFF] FIRST 0x06 -> start shutdown timer");

            ntt_case_poweroff_start_timer();
        }
        else
        {
            DBGPRINT("[POWER_OFF] DUPLICATE 0x06 -> keep existing timer");
        }
    }
    break;
    case CMD_OPEN_CASE:
        {
            DBGPRINT("[CASE] OPEN received");

            g_ntt_case_poweroff_received = false;

            DBGPRINT("[POWER_OFF] 0x07 received, one-shot reset");
            /*
            * NTT:
            * This is the authoritative event that releases
            * the Case-Close retention latch.
            *
            * Pogo/charger events must NEVER clear this latch.
            */
            pmu_ntt_case_closed_latch_set(false);
            DBGPRINT("[NTT_CASE_LATCH] CMD_OPEN_CASE -> CLOSED latch=0");

            /*
             * Fix2: Only a real CLOSED -> OPEN transition may rearm
             * automatic pairing. Repeated UART 0x07 must not undo
             * an OUT_CASE pairing stop.
             */
            if (!s_ntt_pair_case_open_latched)
            {
                s_ntt_pair_case_open_latched = true;
                DBGPRINT("[NTT_PAIR_CASE] OPEN edge accepted");
                ntt_pairing_case_new_open();
            }
            else
            {
                DBGPRINT("[NTT_PAIR_CASE] duplicate OPEN ignored for pairing");
            }
            g_case_state = 1;
            boxChargerStatus.boxIsOpen = true;
            boxChargerStatus.needOpenEarbuds = true;
            g_ntt_case_open_reconnect_authorized = true;
            ntt_case_open_pending = true;
            app_ui_set_local_box_state(IBRT_IN_BOX_OPEN);
            app_ui_sync_box_state(IBRT_IN_BOX_OPEN);
            ntt_case_poweroff_cancel();


            earBudsCloseOff_PogonIn_StopTimer();

        }
        break;

    case CMD_CLOSE_CASE:
        {
            DBGPRINT("[CASE] CLOSE received");
            s_ntt_pair_case_open_latched = false;
            DBGPRINT("[NTT_PAIR_CASE] CLOSE armed next OPEN edge");

            /*
            * Do not shutdown immediately.
            * Mark close state and start delayed check.
            * If CMD_OPEN_CASE comes before timer expires,
            * CMD_OPEN_CASE will stop the timer.
            */
            g_case_state = 0;
            boxChargerStatus.boxIsOpen = false;
            boxChargerStatus.needOpenEarbuds = false;

            wired_uart_get_battery_level();

            enum APP_BATTERY_CHARGER_T charger_status =
                (enum APP_BATTERY_CHARGER_T)app_battery_charger_indication_open();

            DBGPRINT("[CASE_CLOSE] charger=%s",
                    (charger_status == APP_BATTERY_CHARGER_PLUGIN) ?
                    "PLUGIN" : "PLUGOUT");

            /*
            * Only allow shutdown when charger is really detected.
            */
            if (charger_status != APP_BATTERY_CHARGER_PLUGIN)
            {
                DBGPRINT("[CASE_CLOSE] skip shutdown, charger plugout");
                break;
            }

            if (app_is_stack_ready())
            {
        #ifndef BLE_ONLY_ENABLED
                int activeCons = 0;
                int active_phone_cons = 0;
                int activeSourceCons = 0;

                activeCons = app_bt_get_active_cons();
                active_phone_cons = app_bt_count_mobile_link();
                activeSourceCons = btif_me_get_source_activeCons();

                DBGPRINT("CMD_CLOSE_CASE activeCons=%d activeSourceCons=%d active_phone_cons=%d",
                        activeCons,
                        activeSourceCons,
                        active_phone_cons);

        #ifdef IBRT
                if (bts_tws_if_is_tws_link_connected())
                {
                    uint8_t cmd_sync_poweroff_shutdown[1];

                    cmd_sync_poweroff_shutdown[0] = 1;

                    DBGPRINT("%s send APP_TWS_CMD_POWEROFF_SHUTDOWN_SYNC",
                            __func__);

                    tws_ctrl_send_cmd(APP_TWS_CMD_POWEROFF_SHUTDOWN_SYNC,
                                    cmd_sync_poweroff_shutdown,
                                    1);
                }
        #endif
        #endif
            }

            DBGPRINT("[CASE_CLOSE] start delayed shutdown timer");
            ntt_charging_pwron_pending_shutdown = true;
            earBudsCloseOff_PogonIn_StartTimer();
        }
    break;

    case CMD_EAR_RESET:
    {
      
        if (0)
        {
            printf("CMD_EAR_RESET factory reset!!! return ");
            return;
        }
        else {

                uint32_t factory_version;
                int bt_name_ret;
                int ble_name_ret = -1;

                printf("CMD_EAR_RESET factory reset!!!");

                LinkDisconnectDirectly(true);

                /*
                * Delete phone paired records only.
                * Do not delete TWS pairing records.
                */
                wired_uart_remove_all_phone_paired_list();

                /*
                * Clear SDK NV records.
                * Do not call besui_app_clear_all_nvrecord() here
                * because it cannot be linked from this module.
                */
                // nv_record_rebuild(NV_REBUILD_SDK_ONLY);

                /*
                * Restore EQ preset 0.
                */
                handleSetEqIndex(0);
                app_ibrt_customif_cmd_sync_music_eq(0);

                /*
                * Restore default key mapping.
                */
                wired_uart_factory_reset_app_nv();

                /*
                * Read the factory section version before updating names.
                */
                factory_version = factory_section_get_version();

                /*
                * Restore the default Classic Bluetooth device name.
                */
                bt_name_ret = factory_section_set_bt_name(NTT_DEFAULT_BT_NAME,sizeof(NTT_DEFAULT_BT_NAME));

                /*
                * Factory section revision 2 provides a separate BLE name field.
                */
                if (factory_version >= 2)
                {
                    ble_name_ret = factory_section_set_ble_name(NTT_DEFAULT_BLE_NAME,sizeof(NTT_DEFAULT_BLE_NAME));
                }

                /*
                * Set the runtime Classic BT and BLE local names.
                */
                bt_set_local_name(NTT_DEFAULT_BT_NAME);
                bt_set_ble_local_name(NTT_DEFAULT_BLE_NAME);

                printf(
                    "[FACTORY_RESET] factory_ver=%lu bt_name_ret=%d ble_name_ret=%d",
                    (unsigned long)factory_version,
                    bt_name_ret,
                    ble_name_ret);

                /*
                * Reset saved box battery to an invalid value.
                */
                // box_battery_nv_reset();

                /*
                * Clear BLE connection and access-list state.
                */
                bes_ble_gap_disconnect_all();
                bes_ble_gap_clear_white_list_for_mobile();

                osDelay(1000);

                app_reset();
        }
    }
    break;

    case CMD_SET_MAC:
        {
            if (uart_dat_len >= 12 && operateLeftOrRight == isRightEarbuds)
        	{
        		wired_uart_set_peer_address(&uart_cmd_dat[5], 6);
        	}
        }
    	break;
    case CMD_PEER_EAR:
        {
			 if (operateLeftOrRight == isRightEarbuds)
			 {
				 wired_uart_get_battery_level();
			 }
        }
    	break;
    case CMD_VOICE_INDICAT:
    	break;
    case CMD_SET_EARBUD_SHIP_MOD:
       {
    	  DBGPRINT("CMD_SET_EARBUD_SHIP_MOD!!!");
          DBGPRINT("[DUT][SHIPPING] CMD 0x0D received");
          wired_uart_send_cmd_ack_ok();
          osDelay(20);
    	  Icp1205ShipEnable();
    	  app_shutdown();
    	  break;
       }

    case CMD_SET_EARBUD_ENTER_PAIR:
    {
        if (operateLeftOrRight == isRightEarbuds)
        {
            bool tws_connected = bts_tws_if_is_tws_link_connected();
            uint8_t ui_role = app_ibrt_if_get_ui_role();
            if (!ntt_pairing_both_in_case_allowed())
            {
                DBGPRINT("[NTT_PAIR_CASE] reject manual: local/peer not both IN_CASE");
                break;
            }
            DBGPRINT("[NTT_PAIR_CASE] explicit manual pairing authorized without lid edge");

            DBGPRINT( "[NTT_PAIR] enter request ear=%d tws=%d role=%d ui_pairing=%d",isRightEarbuds,tws_connected,ui_role,app_ui_in_pairing_mode());

            /*
            * IMPORTANT:
            *
            * Set manual-pairing gate BEFORE doing anything
            * that can cause a mobile ACL disconnect/reconnect.
            */
            ntt_first_no_mobile_pair_mode = false;
            ntt_manual_pairing_mode = true;
            /*
            * Explicit user / charging-case manual pairing request.
            */
            ntt_user_manual_pairing_request = true;

            DBGPRINT(
                "[NTT_PAIR] enter request ear=%d tws=%d role=%d ui_pairing=%d",
                isRightEarbuds,
                tws_connected,
                ui_role,
                app_ui_in_pairing_mode());

            /*
            * Stop all outgoing mobile reconnect activity:
            *
            * 1. Cancel pending Classic Create Connection
            * 2. Stop ACL reconnect timers
            * 3. Stop profile reconnect timers
            * 4. Clear reconnect queues
            */
            ntt_bt_cancel_all_mobile_reconnect();

            /*
            * If two mobile phones are connected,
            * keep device 0 and disconnect device 1.
            *
            * Since manual-pairing gate is already ON,
            * the disconnection cannot trigger mobile reconnect.
            */
            aiWang_disconnect_second_phone_for_pairing();

            enable_pair_status(1);

            set_pair_status(0);
            set_er_discover_connectable_status(1);

            app_ibrt_if_init_open_box_state_for_evb();

            /*
            * Enter official BES pairing UI.
            */
            if (tws_connected)
            {
                if (TWS_UI_MASTER == ui_role)
                {
                    app_ibrt_if_enter_pairing_after_tws_connected();
                    DBGPRINT("[NTT_PAIR] enter after TWS connected");
                }
                else
                {
                    DBGPRINT("[NTT_PAIR] skip local enter: not UI master");
                }
            }
            else
            {
                app_ui_enter_pairing_mode(IBRT_UI_DISABLE_BT_SCAN_TIMEOUT,false);
                DBGPRINT("[NTT_PAIR] enter local UI pairing");
            }

            /*
            * Remain discoverable/connectable so that Host can:
            *
            * Scan -> Connect -> Pair
            *
            * This does NOT initiate an outgoing connection.
            */
            app_bt_set_access_mode(BTIF_BAM_GENERAL_ACCESSIBLE);
            app_bt_reset_delay_power_off();
            wired_uart_get_battery_level();
            DBGPRINT("[NTT_PAIR] enter requested ui_pairing=%d discover=%d manual=%d",app_ui_in_pairing_mode(),get_er_discover_connectable_status(),ntt_manual_pairing_mode);
        }

        break;
    }
    case CMD_SEND_BOX_BATTERY_LEVEL:
    {
        uint32_t now = hal_sys_timer_get();
        s_ntt_pair_led_cmd_tick = now;
        s_ntt_pair_led_cmd_valid = true;

        if (ntt_last_box_battery_case_tick != 0)
        {
            uint32_t diff_ms = TICKS_TO_MS(now - ntt_last_box_battery_case_tick);

            if (diff_ms < NTT_BOX_BATTERY_CASE_INTERVAL_MS)
            {
                DBGPRINT("[BOX_BAT][SKIP][%s] interval=%u ms",isRightEarbuds == RIGHT_BUDS ? "RIGHT" : "LEFT",diff_ms);
            }
        }

        pmu_ntt_case_closed_latch_set(false);
        DBGPRINT("[NTT_CASE_LATCH] CMD_SEND_BOX_BATTERY_LEVEL -> CASE OPEN latch=0");
		const char *charger_fw = (const char *)boxChargerStatus.boxSoftVersion;
		DBGPRINT("[NTT_CASE_LATCH] Charger FW=%s -> keep latch",charger_fw);
        ntt_case_state_sync_local_update(true);
        ntt_last_box_battery_case_tick = now;
        DBGPRINT("[BOX_BAT][PROCESS][%s] crc=0x%04X",isRightEarbuds == RIGHT_BUDS ? "RIGHT" : "LEFT",crc_dat);
        wired_uart_get_box_battery(&uart_cmd_dat[4],6);

        DBGPRINT("[BOX_BAT][RESULT][%s] CASE=%u L=%u R=%u",
            isRightEarbuds == RIGHT_BUDS ? "RIGHT" : "LEFT",
            boxChargerStatus.boxChargerBattery,
            boxChargerStatus.leftEarBudsBattery,
            boxChargerStatus.rightEarBudsBattery);

        /*
        * Charging case has just supplied fresh CASE battery data.
        *
        * If this ear is TWS Slave, immediately synchronize:
        *
        *   byte[0] = ear battery %
        *   byte[1] = CASE battery %
        *
        * to TWS Master.
        *
        * app_ibrt_customif_cmd_sync_battery_level() itself checks
        * TWS connection and role, therefore it is safe to call here.
        */
        app_ibrt_customif_cmd_sync_battery_level(app_battery_get_percent());

        DBGPRINT("[BOX_BAT][RESULT][%s] CASE=%u L=%u R=%u",isRightEarbuds == RIGHT_BUDS ? "RIGHT" : "LEFT",
            boxChargerStatus.boxChargerBattery,
            boxChargerStatus.leftEarBudsBattery,
            boxChargerStatus.rightEarBudsBattery);

        /*
        * RIGHT ear controls TWS reconnect while in case.
        *
        * Do not trigger TWS pairing for every BOX battery packet.
        * Retry at most once every 3 seconds.
        */
        if (isRightEarbuds == RIGHT_BUDS)
        {
            bool tws_connected = bts_tws_if_is_tws_link_connected();
            bool tws_connecting = bts_tws_if_is_tws_link_connecting();
            bool mobile_connected = app_bt_ibrt_has_mobile_link_connected();
            DBGPRINT("[NTT_TWS][BOX] connected=%d connecting=%d mobile=%d",tws_connected,tws_connecting,mobile_connected);
            if (tws_connected)
            {
                /*
                * TWS already connected.
                * Clear retry timing so a future disconnect
                * can start a fresh 3-second retry cycle.
                */
                ntt_last_box_tws_reconnect_tick = 0;
                DBGPRINT("[NTT_TWS][BOX] RIGHT TWS connected, resend case state");
                ntt_case_state_sync_resend();
            }
            else
            {
                uint32_t tws_retry_diff_ms = (ntt_last_box_tws_reconnect_tick == 0) ?
                        NTT_BOX_TWS_RECONNECT_INTERVAL_MS :
                        TICKS_TO_MS(now - ntt_last_box_tws_reconnect_tick);

                DBGPRINT("[NTT_TWS][BOX] disconnected retry_diff=%u ms",tws_retry_diff_ms);

                /*
                * Important:
                *
                * 1. Do not re-enter pairing while a TWS
                *    connection is already in progress.
                *
                * 2. Do not enter TWS pairing while a phone
                *    connection exists, otherwise TWS_PAIRING
                *    may interfere with the mobile connection.
                *
                * 3. Retry at most once every 3 seconds.
                */
                if (ntt_dut_speech_tx_1mic_ns_bypass_get() || ntt_dtm_nv_peer_state(false) == 0)
                {
                    DBGPRINT("[NTT_TWS][BOX][FIX2] skip retry: DTM/unbound");
                }
                else if (!tws_connecting && !mobile_connected && !ntt_manual_pairing_mode && (tws_retry_diff_ms >= NTT_BOX_TWS_RECONNECT_INTERVAL_MS))
                {
                    ntt_last_box_tws_reconnect_tick = now;
                    DBGPRINT("[NTT_TWS][BOX] TWS disconnected -> start power-on TWS pairing");
                    app_ibrt_start_power_on_tws_pairing();
                }
                else
                {
                    DBGPRINT("[NTT_TWS][BOX] skip retry connecting=%d mobile=%d diff=%u",tws_connecting,mobile_connected,tws_retry_diff_ms);
                }
            }
        }
        else
        {
            /*
            * LEFT does not initiate TWS pairing.
            * It only resends its case state after TWS
            * has been established.
            */
            if (bts_tws_if_is_tws_link_connected())
            {
                DBGPRINT("[NTT_TWS][BOX] LEFT TWS connected, resend case state");
                ntt_case_state_sync_resend();
            }
        }

        break;
    }
    case CMD_SEND_DUT_MODE:
        {
            if (operateLeftOrRight == isRightEarbuds)
            {
                DBGPRINT("CMD_SEND_DUT_MODE");
                wired_uart_send_cmd_ack_ok();
                osDelay(20);
                communication_stop();
                osDelay(10);
                hal_sw_bootmode_clear(HAL_SW_BOOTMODE_REBOOT);
                app_factorymode_enter();
            }
        }
        break;
    case CMD_SEND_EAR_PUTIN:
    {
        /*
        * 更新舊有充電盒狀態。
        */
        g_case_state = 1;

        boxChargerStatus.boxIsOpen = true;
        boxChargerStatus.needOpenEarbuds = true;

        /*
        * 放入充電盒後保持耳機開機，
        * 不啟動原本的 Pogo-in 關機計時器。
        */
        //earBudsCloseOff_PogonIn_StopTimer();

        DBGPRINT("[CASE] EAR_PUTIN -> keep power on");

        /*
        * 重要：
        *
        * 通知新的 TWS Case State Sync：
        * 本機已經進入充電盒。
        *
        * 這裡會觸發：
        *
        * ntt_case_state_local_changed_callback(IN_CASE)
        *     -> ntt_case_check_pause_music_when_both_in()
        *     -> app_key_handle_pause_music_on_pogo_in()
        *
        * 同時會把 IN_CASE 狀態同步給另一耳。
        */
        ntt_case_state_sync_local_update(NTT_CASE_STATE_IN_CASE);
        DBGPRINT("[NTT_INBOX] CMD=0x11 -> IN_CASE; preserve mobile link, block new opening reconnect");
        DBGPRINT("[CASE] EAR_PUTIN -> notify IN_CASE");
        wired_uart_send_cmd_ack_ok();
    }
    break;
    case CMD_SEND_DTM_MODE:
    {
        DBGPRINT("[DUT] Enter DTM mode");

        /* Disable 1-Mic Noise Suppression */
        ntt_dut_speech_tx_1mic_ns_bypass_set(1);
        DBGPRINT("[DUT] TX 1Mic NS -> BYPASS");
        osDelay(50);
        dtm_enter_pairing_mode();
    }
    break;
    default:
       break;
    }
}

static void wired_uart_communication_post_msg(uint8_t *uart_data, uint8_t len)
{
    APP_MESSAGE_BLOCK msg;
    //DBGPRINT("%s", __func__);
    msg.mod_id = APP_MODUAL_AIWANG_WIRED_UART;
    msg.msg_body.message_Param2 = len;
    app_mailbox_put(&msg);
	//handle_key_event(ACTION_IDLE_MUSIC,CLICK_SINGLE);
}

static void wired_uart_communication_rx_data_pre(uint8_t *data_buf, uint8_t data_len)
{
	if( data_buf[0] != 0x55 || data_len < 3) return;

    g_ntt_1wire_active = true;
    g_ntt_1wire_last_rx_time = hal_sys_timer_get();

    DBGPRINT("[NTT_1WIRE_RX] len=%u first=0x%02X cmd=0x%02X",
        data_len,
        data_buf[0],
        (data_len >= 3) ? data_buf[2] : 0xFF);

    REL_TRACE_NOCRLF(0, "[NTT_1WIRE_RX] DATA: ");
    DUMP8("%02X ", data_buf, data_len);

	memset(wiredUartReceiveData, 0x00, MAX_RX_SIZE);
	memcpy(wiredUartReceiveData, data_buf, (data_len>MAX_RX_SIZE?MAX_RX_SIZE:data_len));
	wired_uart_communication_post_msg(data_buf, (data_len>MAX_RX_SIZE?MAX_RX_SIZE:data_len));
}

static int wired_uart_communication_msg_handle_process(APP_MESSAGE_BODY *msg_body)
{
    uint8_t data_len = 0;
    //DBGPRINT("%s", __func__);
    data_len = (uint8_t)msg_body->message_Param2;
    //DBGPRINT("wired_uart_communication_rx: ");
    //DUMP8("%02x ", wiredUartReceiveData, data_len);
    wired_uart_communication_cmd_handle_process(wiredUartReceiveData, data_len);
    return 0;
}

/**
 * @brief 串口空闲超时回调函数
 * @param argument 回调参数（未使用）
 */
static void uart_idle_timeout_callback(void const *argument)
{
    int8_t charging = app_battery_is_charging();
    uint8_t icp1205_reg10 = 0xFF;
    uint8_t chrg_sts2 = 0xFF;
    uint32_t ret = 0;
    //bool ota_reboot = g_ntt_ota_reboot_boot;
    bool key_reboot = g_ntt_power_key_boot;
    bool case_closed_latch = pmu_ntt_case_closed_latch_get();

    bool vin = false;
    bool uvlo = false;
    bool ovp = false;
    bool shorted = false;
    bool vin_normal = false;

    /* Test20: The case can briefly stop 1-Wire traffic during boot.
     * A single 2s idle must not revoke an authorized auto-pair OPEN edge.
     * This exception is one-shot; a further timeout takes the normal
     * OUT_CASE path, preserving genuine POGO removal detection.
     */
    if (!s_ntt_boot_pair_uart_grace_used &&
        ntt_pairing_case_boot_uart_grace_allowed())
    {
        s_ntt_boot_pair_uart_grace_used = true;
        DBGPRINT("[NTT_PAIR_CASE][TEST20] boot UART idle: defer OUT_CASE %dms",
                 NTT_BOOT_PAIR_UART_GRACE_MS);
        if (uart_idle_timer_id != NULL &&
            osTimerStart(uart_idle_timer_id, NTT_BOOT_PAIR_UART_GRACE_MS) == osOK)
        {
            return;
        }
        DBGPRINT("[NTT_PAIR_CASE][TEST20] grace timer failed, use normal OUT_CASE");
    }

    g_ntt_1wire_active = false;
#ifdef IBRT
    s_ntt_bat_uart_idle_seen = true;
#endif

    /*
    * NTT:
    * Clear OTA reboot protection after OTA has finished.
    *
    * g_ntt_ota_reboot_boot is captured at boot time.
    * It must not remain active after OTA is no longer running.
    */
    if (g_ntt_ota_reboot_boot)
    {
        if (!app_get_bes_ota_state())
        {
            g_ntt_ota_reboot_boot = false;
            DBGPRINT("[NTT_OTA_BOOT] OTA finished, clear ota_reboot=0");
        }
    }

    bool ota_reboot = g_ntt_ota_reboot_boot;

    DBGPRINT("UART idle timeout detected! No data received for %dms, charging=%d ota_reboot=%d power_key=%d",
        UART_IDLE_TIMEOUT_MS,
        charging,
        ota_reboot,
        key_reboot);

    aiwang_box_battery_update_enable(false);

    /*
     * UART idle does not mean out of case.
     * If charging is still active, keep CASE CLOSED.
     */
    if (charging)
    {
        DBGPRINT("[NTT_INBOX] UART idle but still charging -> keep CASE CLOSED");

        set_er_inbox_status(1);        

        app_ui_set_local_box_state(IBRT_IN_BOX_CLOSED);
        app_ui_sync_box_state(IBRT_IN_BOX_CLOSED);

        goto exit;
    }

    /*
     * charging == 0 does NOT always mean OUT_CASE.
     *
     * Read live ICP1205 Reg10 and CHRG_STS2.
     */
    ret = readDataFrom_ICP1205(ICP1205_COMM_CON,&icp1205_reg10,1);

    chrg_sts2 = icp1205_get_chrg_sts2();

    /*
     * Decode CHRG_STS2.
     *
     * VIN_NORMAL:
     *   VIN   = 1
     *   UVLO  = 0
     *   OVP   = 0
     */
    vin     = !!(chrg_sts2 & CHRGSTS2_VIN_STS);
    uvlo    = !!(chrg_sts2 & CHRGSTS2_VIN_UVLO_STS);
    ovp     = !!(chrg_sts2 & CHRGSTS2_VIN_OVP_STS);
    shorted = !!(chrg_sts2 & CHRGSTS2_SHORT_STS);

    vin_normal = vin && !uvlo && !ovp;

    if (ret != 0)
    {
        DBGPRINT("[NTT_CASE_CHECK] Read ICP1205 Reg10 failed ret=%d STS2=0x%02X VIN=%d UVLO=%d OVP=%d SHORT=%d",
            ret,
            chrg_sts2,
            vin,
            uvlo,
            ovp,
            shorted);
    }
    else
    {
        DBGPRINT("[NTT_CASE_CHECK] charging=0 Reg10_live=0x%02X Reg10_cache=0x%02X STS2=0x%02X VIN=%d UVLO=%d OVP=%d SHORT=%d VIN_NORMAL=%d ota=%d key=%d",
            icp1205_reg10,
            Icp1205_Reg10_get(),
            chrg_sts2,
            vin,
            uvlo,
            ovp,
            shorted,
            vin_normal,
            ota_reboot,
            key_reboot);
    }

    /*
     * NTT:
     * VIN_NORMAL means ICP1205 still detects normal VIN.
     *
     * Even if app_battery_is_charging() == 0 and UART becomes idle,
     * do NOT enter OUT_CASE / shutdown flow.
     *
     * Keep earbud powered on.
     */
    if (vin_normal || key_reboot || ota_reboot)
    {
        DBGPRINT("[NTT_POWER_KEEP] VIN_NORMAL STS2=0x%02X VIN=%d UVLO=%d OVP=%d -> KEEP POWER ON",
            chrg_sts2,
            vin,
            uvlo,
            ovp);

        /*
        * Original OUT_CASE processing continues here...
        */

        pmu_ntt_case_closed_latch_set(false);

        DBGPRINT(
            "[NTT_OUTBOX] "
            "UART idle + charging=0 "
            "Reg10=0x%02X STS2=0x%02X -> CASE OPEN latch=0",
            icp1205_reg10,
            chrg_sts2);

        set_er_inbox_status(0);
        ntt_audio_output_mute_refresh();
        ntt_case_state_sync_local_update(false);

        app_ui_set_local_box_state(IBRT_OUT_BOX);
        app_ui_sync_box_state(IBRT_OUT_BOX);

        /*
        * Keep your existing OUT_CASE / pairing handling below here.
        */
        /*
         * Important:
         * Do NOT start/continue OUT_CASE shutdown decision here.
         */
        goto exit;
    }

    /*
     * Existing CASE CLOSED protection.
     *
     * NOTE:
     * Reg10 bit4 is COMM transparent-mode status.
     * Use live Reg10 here instead of stale cached Reg10.
     */

    DBGPRINT("[NTT_CASE_CHECK] latch=%d Reg10=0x%02X STS2=0x%02X ota=%d key=%d",
        case_closed_latch,
        icp1205_reg10,
        chrg_sts2,
        ota_reboot,
        key_reboot);

    /*
    * If latch == 0, CASE OPEN has already been confirmed.
    *
    * UART idle / STS2 / Reg10 must NOT force the state back to CASE CLOSED.
    * Keep the earbud powered on.
    */
    if (!case_closed_latch)
    {
        DBGPRINT("[NTT_POWER_KEEP] latch=0 -> CASE OPEN confirmed, keep power ON");

        /*
        * Original OUT_CASE processing continues here...
        */

        pmu_ntt_case_closed_latch_set(false);

        DBGPRINT(
            "[NTT_OUTBOX] "
            "UART idle + charging=0 "
            "Reg10=0x%02X STS2=0x%02X -> CASE OPEN latch=0",
            icp1205_reg10,
            chrg_sts2);

        set_er_inbox_status(0);
        ntt_audio_output_mute_refresh();
        ntt_case_state_sync_local_update(false);

        app_ui_set_local_box_state(IBRT_OUT_BOX);
        app_ui_sync_box_state(IBRT_OUT_BOX);

        /*
        * Keep your existing OUT_CASE / pairing handling below here.
        */

        /*
        * Do not set inbox=1.
        * Do not set IBRT_IN_BOX_CLOSED.
        * Do not restart shutdown flow.
        */
        goto exit;
    }

    /*
    * Only when latch == 1 are we allowed to maintain CASE CLOSED.
    */
    if ((ret == 0) &&
        (
            ((chrg_sts2 == 0x00) &&
            ((icp1205_reg10 == 0x13) || ((icp1205_reg10 == 0x03) &&
            !ota_reboot &&
            !key_reboot)))
            ||
            ((chrg_sts2 == 0x80) &&
            (icp1205_reg10 == 0x03))
        ))
    {
        DBGPRINT("[NTT_INBOX] latch=1 UART idle + charging=0 Reg10=0x%02X STS2=0x%02X ota=%d key=%d -> keep CASE CLOSED",
            icp1205_reg10,
            chrg_sts2,
            ota_reboot,
            key_reboot);

        /*
        * latch is already 1.
        * No need to recreate CLOSED state from UART idle.
        */
        set_er_inbox_status(1);

        app_ui_set_local_box_state(IBRT_IN_BOX_CLOSED);
        app_ui_sync_box_state(IBRT_IN_BOX_CLOSED);

        goto exit;
    }

    /*
     * Original OUT_CASE processing continues here...
     */

    pmu_ntt_case_closed_latch_set(false);

    DBGPRINT(
        "[NTT_OUTBOX] "
        "UART idle + charging=0 "
        "Reg10=0x%02X STS2=0x%02X -> CASE OPEN latch=0",
        icp1205_reg10,
        chrg_sts2);

    set_er_inbox_status(0);
    ntt_audio_output_mute_refresh();
    ntt_case_state_sync_local_update(false);

    app_ui_set_local_box_state(IBRT_OUT_BOX);
    app_ui_sync_box_state(IBRT_OUT_BOX);

    /*
     * Keep your existing OUT_CASE / pairing handling below here.
     */

exit:
    osTimerDelete(uart_idle_timer_id);
    uart_idle_timer_id = NULL;
#ifdef IBRT
    /* The existing UI decision is finished. Only the separate hardware
     * evidence check can enable the APP battery filter. */
    ntt_app_battery_case_contact_check();
#endif
}

/**
 * @brief 初始化串口空闲检测
 * @param uart_id 串口ID
 */
void uart_idle_detection_init(void)
{
    DBGPRINT("%s", __func__);
    // 创建空闲定时器
    if (uart_idle_timer_id == NULL) {
        uart_idle_timer_id = osTimerCreate(osTimer(UART_IDLE_TIMER), osTimerOnce, NULL);
        if (uart_idle_timer_id == NULL) {
            printf("Failed to create UART idle timer\n");
            return;
        }
    }
    
    // 启动定时器
    osTimerStart(uart_idle_timer_id, UART_IDLE_TIMEOUT_MS);

}

void wired_uart_communication_modual_init(void)
{
    DBGPRINT("%s", __func__);
    if(!wiredUartInitFlag)
    {
        DBGPRINT("wiredUartInitFlag = 0\n");
        /*
         * Capture OTA reboot flag as early as possible.
         */
        ntt_ota_reboot_flag_init();
        ntt_poweron_reason_init();

        DBGPRINT("%s", __func__);
        app_set_threadhandle(APP_MODUAL_AIWANG_WIRED_UART, wired_uart_communication_msg_handle_process);
        communication_init();
        communication_receive_register_callback(wired_uart_communication_rx_data_pre);
        wiredUartInitFlag = true;
		//osDelay(200);
		//communication_stop();
		
		// 启动 Pogo Pin 监控
    	//start_pogo_pin_monitor();

		uart_idle_detection_init();

        if (ntt_boot_case_timer == NULL)
        {
            ntt_boot_case_timer = osTimerCreate(osTimer(NTT_BOOT_CASE_CHECK),osTimerOnce,NULL);

            if (ntt_boot_case_timer == NULL)
            {
                DBGPRINT("[NTT_BOOT_CASE] Timer create failed");
            }
        }

        if (ntt_boot_case_timer != NULL)
        {
            osStatus status = osTimerStart(ntt_boot_case_timer,NTT_BOOT_CASE_CHECK_MS);
            DBGPRINT("[NTT_BOOT_CASE] Timer start status=%d",status);
        }

    }
}
