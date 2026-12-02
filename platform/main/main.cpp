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
#include "plat_addr_map.h"
#include "analog.h"
#include "apps.h"
#include "app_bt_stream.h"
#include "app_trace_rx.h"
#include "cmsis.h"
#include "hal_bootmode.h"
#include "hal_cmu.h"
#include "hal_dma.h"
#include "hal_gpio.h"
#include "hal_iomux.h"
#include "hal_location.h"
#include "hal_norflash.h"
#include "hal_sleep.h"
#include "hal_timer.h"
#include "hal_trace.h"
#include "hal_wdt.h"
#include "hwtimer_list.h"
#include "mpu_cfg.h"
#include "norflash_api.h"
#include "pmu.h"
#include "stdlib.h"
#include "tgt_hardware.h"
#include "app_utils.h"
#include "watchdog/watchdog.h"
#include "hal_evr.h"
#include "factory_section.h"

#ifdef RTOS
#include "cmsis_os.h"
#include "app_factory.h"
#endif

#ifdef RAM_DUMP_TO_FLASH
#include "ramdump_section.h"
#endif

#ifdef CORE_DUMP_TO_FLASH
#include "coredump_section.h"
#endif

#ifdef BTH_IN_ROM
#include "bth_rom_init.h"
#endif

#include "string.h"

#if defined(ARM_CMNS)
extern "C" {
#include "tz_trace_ns.h"
#include "tz_interface.h"
}
#endif

#if defined(SPA_AUDIO_SEC)
#include "parser.h"
#endif
#ifdef BESUI_TWS_EN
#include "twsui_comm.h"
#include "besui_common.h"
#endif
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
extern "C" void ntt_icp1205_shutdown_diag(bool final_snapshot);
#endif
extern "C" bool ntt_case_poweroff_is_open_cancelled(void);
extern "C" void log_dump_init(void);
extern "C" void crash_dump_init(void);
#ifdef USER_SECURE_BOOT
extern "C" int user_secure_boot_check(void);
extern "C" void security_boot_jump_to_next_entry(void);
#endif

#ifdef FIRMWARE_REV
#define SYS_STORE_FW_VER(x) \
      if(fw_rev_##x) { \
        *fw_rev_##x = fw.softwareRevByte##x; \
      }

typedef struct
{
    uint8_t softwareRevByte0;
    uint8_t softwareRevByte1;
    uint8_t softwareRevByte2;
    uint8_t softwareRevByte3;
} FIRMWARE_REV_INFO_T;

#if defined(BESUI_TWS_EN) || defined(BESUI_STEREO_EN)
#define SOFT_H  (SOFTWARE_VERSION_INFO/100)
#define SOFT_M  (SOFTWARE_VERSION_INFO%100/10)
#define SOFT_L  (SOFTWARE_VERSION_INFO%100%10)

static FIRMWARE_REV_INFO_T fwRevInfoInFlash __attribute((section(".fw_rev"))) = {0, SOFT_H, SOFT_M, SOFT_L};
#else
static FIRMWARE_REV_INFO_T fwRevInfoInFlash __attribute((section(".fw_rev"))) = {'0', '4', '0', '3'};
#endif
FIRMWARE_REV_INFO_T fwRevInfoInRam;

extern "C" void system_get_info(uint8_t *fw_rev_0, uint8_t *fw_rev_1,
    uint8_t *fw_rev_2, uint8_t *fw_rev_3)
{
  FIRMWARE_REV_INFO_T fw = fwRevInfoInFlash;

  SYS_STORE_FW_VER(0);
  SYS_STORE_FW_VER(1);
  SYS_STORE_FW_VER(2);
  SYS_STORE_FW_VER(3);
}
#endif

#if defined(_AUTO_TEST_)
static uint8_t fwversion[4] = {0,0,1,0};

void system_get_fwversion(uint8_t *fw_rev_0, uint8_t *fw_rev_1,
    uint8_t *fw_rev_2, uint8_t *fw_rev_3)
{
    *fw_rev_0 = fwversion[0];
    *fw_rev_1 = fwversion[1];
    *fw_rev_2 = fwversion[2];
    *fw_rev_3 = fwversion[3];
}
#endif

static osThreadId main_thread_tid = NULL;

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
static volatile enum NTT_PROTECTION_SHUTDOWN_REASON_T g_ntt_protection_reason =
    (enum NTT_PROTECTION_SHUTDOWN_REASON_T)0;

extern "C" void app_shutdown_for_protection(
    enum NTT_PROTECTION_SHUTDOWN_REASON_T reason, uint16_t sample_mv)
{
    uint32_t lock = int_lock();
    bool first = pmu_ntt_protection_shutdown_begin();
    /* A critical voltage takes priority even if NTC triggered first. */
    if (first || reason == NTT_PROTECT_LOW_VOLTAGE)
        g_ntt_protection_reason = reason;
    int_unlock(lock);

    if (!first)
        return;

    TR_INFO(TR_MOD(MAIN), "[NTT_PROTECT] REQUEST reason=%d sample_mv=%u latch=%d",
            reason, sample_mv, pmu_ntt_case_closed_latch_get());
    /* CMSIS signal setting is permitted from ADC/IRQ context. Do not
     * call the normal system_shutdown priority-changing API here. */
    if (main_thread_tid != NULL)
        osSignalSet(main_thread_tid, 0x4);
}

static void ntt_protection_force_poweroff(void)
{
    /* Reassert immediately before PMU poweroff, even if a case event or
     * a reset signal arrived during the normal shutdown sequence. */
    pmu_ntt_case_closed_latch_set(true);
    hal_sw_bootmode_clear(HAL_SW_BOOTMODE_REBOOT);
    TR_INFO(TR_MOD(MAIN), "[NTT_PROTECT] FINAL_POWEROFF reason=%d latch=%d",
            g_ntt_protection_reason, pmu_ntt_case_closed_latch_get());
    pmu_shutdown();
}
#endif

extern "C" int system_shutdown(void)
{
    TR_INFO(TR_MOD(MAIN), "system_shutdown!!");
    osThreadSetPriority(main_thread_tid, osPriorityRealtime);
    osSignalSet(main_thread_tid, 0x4);
    return 0;
}

extern "C" int system_reset(void)
{
    osThreadSetPriority(main_thread_tid, osPriorityRealtime);
    osSignalSet(main_thread_tid, 0x8);
    return 0;
}

extern "C" int signal_send_to_main_thread(uint32_t signals)
{
    osSignalSet(main_thread_tid, signals);
    return 0;
}

#ifdef BESUI_TWS_EN
void twsui_gpio_init(void)
{
    if (app_shipmode_gpio_cfg.pin != HAL_IOMUX_PIN_NUM)
    {
        hal_iomux_init((struct HAL_IOMUX_PIN_FUNCTION_MAP *)&app_shipmode_gpio_cfg, 1);
        hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_shipmode_gpio_cfg.pin, HAL_GPIO_DIR_OUT, 0);
    }
}
#endif

int tgt_hardware_setup(void)
{
#ifdef __APP_USE_LED_INDICATE_IBRT_STATUS__
    for (uint8_t i=0;i<3;i++){
        hal_iomux_init((struct HAL_IOMUX_PIN_FUNCTION_MAP *)&cfg_ibrt_indication_pinmux_pwl[i], 1);
        if(i==0)
            hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)cfg_ibrt_indication_pinmux_pwl[i].pin, HAL_GPIO_DIR_OUT, 0);
        else
            hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)cfg_ibrt_indication_pinmux_pwl[i].pin, HAL_GPIO_DIR_OUT, 1);
    }
#endif

#ifdef BESUI_TWS_EN
    twsui_gpio_init();
#else
#if CFG_HW_PWL_NUM > 0
    hal_iomux_init((struct HAL_IOMUX_PIN_FUNCTION_MAP *)cfg_hw_pinmux_pwl, sizeof(cfg_hw_pinmux_pwl)/sizeof(struct HAL_IOMUX_PIN_FUNCTION_MAP));
#endif

    if (app_battery_ext_charger_indicator_cfg.pin != HAL_IOMUX_PIN_NUM){
        hal_iomux_init((struct HAL_IOMUX_PIN_FUNCTION_MAP *)&app_battery_ext_charger_indicator_cfg, 1);
        hal_gpio_pin_set_dir((enum HAL_GPIO_PIN_T)app_battery_ext_charger_indicator_cfg.pin, HAL_GPIO_DIR_IN, 1);
    }
#endif
    return 0;
}

#if defined(ROM_UTILS_ON)
void rom_utils_init(void);
#endif

#ifdef FPGA
uint32_t a2dp_audio_more_data(uint8_t *buf, uint32_t len);
uint32_t a2dp_audio_init(void);
extern "C" void app_audio_manager_open(void);
extern "C" uint32_t hal_iomux_init(const struct HAL_IOMUX_PIN_FUNCTION_MAP *map, uint32_t count);
void app_overlay_open(void);

extern "C" int app_os_init(void);
extern "C" uint32_t af_open(void);
extern "C" int list_init(void);
extern "C" void app_audio_open(void);


volatile uint32_t ddddd = 0;

#if defined(AAC_TEST)
#include "app_overlay.h"
int decode_aac_frame_test(unsigned char *pcm_buffer, unsigned int pcm_len);
#define AAC_TEST_PCM_BUFF_LEN (4096)
unsigned char aac_test_pcm_buff[AAC_TEST_PCM_BUFF_LEN];
#endif

#endif

#if defined(_AUTO_TEST_)
extern int32_t at_Init(void);
#endif

#ifdef DEBUG_MODE_USB_DOWNLOAD
static void process_usb_download_mode(void)
{
    if (pmu_charger_get_status() == PMU_CHARGER_PLUGIN && hal_pwrkey_pressed()) {
        hal_sw_bootmode_set(HAL_SW_BOOTMODE_FORCE_USB_DLD);
        pmu_reboot();
    }
}
#endif

#if RTT_APP_SUPPORT
extern "C" void platform_console_init(void)
{
    hwtimer_init();
    hal_audma_open();
    hal_gpdma_open();

#ifdef DEBUG
#if (DEBUG_PORT == 1)
    hal_iomux_set_uart0();
    {
        hal_trace_open(HAL_TRACE_TRANSPORT_UART0);
    }
#endif

#if (DEBUG_PORT == 2)
    {
        hal_iomux_set_analog_i2c();
    }
    hal_iomux_set_uart1();
    hal_trace_open(HAL_TRACE_TRANSPORT_UART1);
#endif
#endif
}
#endif

WEAK void hw_revision_checker(void)
{

}

void app_secure_nse_init(void)
{
    MAIN_TRACE(1,"%s line:%d",__func__,__LINE__);
    POSSIBLY_UNUSED uint32_t s_time;
    POSSIBLY_UNUSED uint32_t e_time;

    s_time = hal_fast_sys_timer_get();

    //TO DO
    for(uint32_t i = 0;i<2000;i++){
        __NOP();
    }

    e_time = hal_fast_sys_timer_get();

    MAIN_TRACE(1,"time cost %d",FAST_TICKS_TO_US(e_time - s_time));
}

#if defined(ARM_CMNS)
static int tz_flash_read(void)
{
    enum HAL_NORFLASH_RET_T ret;
    uint32_t magic_num;
    ret = hal_norflash_read(HAL_FLASH_ID_0, FLASH_BASE, (uint8_t *)(&magic_num), sizeof(magic_num));
    if (ret != HAL_NORFLASH_OK) {
        MAIN_TRACE(0, "FLASH read error:%d", ret);
        return -1;
    }

    MAIN_TRACE(0, "FLASH read success. magic_num:0x%x", magic_num);
    return 0;
}


void boot_secure_nse_boot_init(void)
{
    int ret;
    char str[30];

    cmns_trace_init();

    MAIN_TRACE(0, "%s, cmns_trace_init done", __func__);

    // Let idle task run
    osDelay(10);

    memset(str, 0, sizeof(str));

    ret = get_demo_string(str, sizeof(str));
    MAIN_TRACE(0, "cmse demo string(ret:%d):%s", ret, str);

    tz_flash_read();

}
#endif

#if RTT_APP_SUPPORT || defined(CHIP_SUBSYS_SENS)
int main_enter(void)
#else
int main(void)
#endif
{
    uint8_t sys_case = 0;
    int ret = 0;

    hw_revision_checker();

#if !defined(BLE_ONLY_ENABLED)
    app_wdt_open(15);
#else
    app_wdt_open(30);
#endif

#ifdef __FACTORY_MODE_SUPPORT__
    uint32_t bootmode = hal_sw_bootmode_get();
#endif

#ifdef DEBUG_MODE_USB_DOWNLOAD
    process_usb_download_mode();
#endif

    tgt_hardware_setup();

#if defined(ROM_UTILS_ON)
    rom_utils_init();
#endif

    main_thread_tid = osThreadGetId();

    hwtimer_init();

    hal_dma_set_delay_func((HAL_DMA_DELAY_FUNC)osDelay);
    hal_audma_open();
    hal_gpdma_open();
    norflash_api_init();
#if defined(DUMP_LOG_ENABLE)
    log_dump_init();
#endif
#if (defined(DUMP_CRASH_LOG) || defined(TOTA_CRASH_DUMP_TOOL_ENABLE))
    crash_dump_init();
#endif

#if defined(RAM_DUMP_TO_FLASH)
    ramdump_to_flash_init();
#endif

#ifdef CORE_DUMP_TO_FLASH
    coredump_to_flash_init();
#endif

    app_reset_gpio_status();

#ifdef DEBUG
#if (DEBUG_PORT == 1)
    hal_iomux_set_uart0();
#ifdef __FACTORY_MODE_SUPPORT__
    if (!(bootmode & HAL_SW_BOOTMODE_FACTORY))
#endif
    {
        hal_trace_open(HAL_TRACE_TRANSPORT_UART0);
    }
#endif

#if (DEBUG_PORT == 2)
#ifdef __FACTORY_MODE_SUPPORT__
    if (!(bootmode & HAL_SW_BOOTMODE_FACTORY))
#endif
    {
        hal_iomux_set_analog_i2c();
    }
    hal_iomux_set_uart1();
    hal_trace_open(HAL_TRACE_TRANSPORT_UART1);
#endif

#if (DEBUG_PORT == 3)
#ifdef __FACTORY_MODE_SUPPORT__
    if (!(bootmode & HAL_SW_BOOTMODE_FACTORY))
#endif
    {
        hal_iomux_set_analog_i2c();
    }
    hal_iomux_set_uart2();
    hal_trace_open(HAL_TRACE_TRANSPORT_UART2);
#endif

    hal_sleep_start_stats(10000, 10000);
    hal_trace_set_log_level(TR_LEVEL_DEBUG);
#endif

    hal_iomux_ispi_access_init();

    system_power_on_callback();

#ifndef FPGA
    hal_norflash_show_id_state(HAL_FLASH_ID_0, true);

    // Software will load the factory data and user data from the bottom TWO sectors from the flash,
    // the FLASH_SIZE defined is the common.mk must be equal or greater than the actual chip flash size,
    // otherwise the ota will load the wrong information
    uint32_t actualFlashSize = hal_norflash_get_flash_total_size(HAL_FLASH_ID_0);
    if (FLASH_SIZE > actualFlashSize)
    {
        MAIN_TRACE_IMM(0,"Wrong FLASH_SIZE defined in target.mk!");
        MAIN_TRACE_IMM(2,"FLASH_SIZE is defined as 0x%x while the actual chip flash size is 0x%x!", FLASH_SIZE, actualFlashSize);
        MAIN_TRACE_IMM(1,"Please change the FLASH_SIZE in common.mk to 0x%x to enable the OTA feature.", actualFlashSize);
        ASSERT(false, " ");
    }
#endif

    mpu_cfg();
#if !defined(__SUBSYS_ONLY__)
    pmu_open();
    analog_open();
#endif

#ifdef SBC_RAM_OPT_1306
    extern void init_1306_sbc_rom_api();
    init_1306_sbc_rom_api();
#endif

#ifdef BTH_IN_ROM
    bth_rom_init();
#endif

    srand(hal_sys_timer_get());

#ifdef EVR_TRACING
    hal_evr_init(0);
#endif

#if defined(_AUTO_TEST_)
    at_Init();
#endif
    factory_section_open();

#ifdef FPGA

    TR_INFO(TR_MOD(MAIN), "\n[best of best of best...]\n");
    TR_INFO(TR_MOD(MAIN), "\n[ps: w4 0x%x,2]", &ddddd);

    ddddd = 1;
    while (ddddd == 1);
    TR_INFO(TR_MOD(MAIN), "bt start");

    list_init();

    app_os_init();
    a2dp_audio_init();

    af_open();
    app_audio_open();
    app_audio_manager_open();
    app_overlay_open();

#if defined(AAC_TEST)
    app_overlay_select(APP_OVERLAY_A2DP_AAC);
    decode_aac_frame_test(aac_test_pcm_buff, AAC_TEST_PCM_BUFF_LEN);
#endif

    SAFE_PROGRAM_STOP();

#else // !FPGA

#if defined( __FACTORY_MODE_SUPPORT__) && !defined(SLIM_BTC_ONLY)
    if (bootmode & HAL_SW_BOOTMODE_FACTORY){
        hal_sw_bootmode_clear(HAL_SW_BOOTMODE_FACTORY);
        ret = app_factorymode_init(bootmode);

    }else if(bootmode & HAL_SW_BOOTMODE_CALIB){
        hal_sw_bootmode_clear(HAL_SW_BOOTMODE_CALIB);
        ret = app_factorymode_calib_only();
    }
#ifdef __USB_COMM__
    else if(bootmode & HAL_SW_BOOTMODE_CDC_COMM)
    {
        hal_sw_bootmode_clear(HAL_SW_BOOTMODE_CDC_COMM);
        ret = app_factorymode_cdc_comm();
    }
#endif
    else
#endif
    {
//    demo_bin_aes_crypt_main();
#if defined(ARM_CMNS)
    boot_secure_nse_boot_init();
#endif
#ifdef SPA_AUDIO_SEC
    tz_customer_load_ram_ramx_section_info_t info = {0};
#if defined(ARM_CMNS)
    MAIN_TRACE(0,"start to jump to trust zone");

    info.flash_addr = (unsigned int )inc_enc_bin_sec_start;
    info.dst_text_sramx_addr_start = (unsigned int )__customer_load_sram_text_start__;
    info.dst_text_sramx_addr_end = (unsigned int )__customer_load_sram_text_end__;
    info.dst_data_sram_addr_start = (unsigned int )__customer_load_ram_data_start__;
    info.dst_data_sram_addr_end = (unsigned int )__customer_load_ram_data_end__;
#endif
    uint32_t lock = int_lock();
    sec_decrypted_section_load_init((void*)&info);
    int_unlock(lock);
#endif

#ifdef FIRMWARE_REV
        fwRevInfoInRam = fwRevInfoInFlash;
        TR_INFO(TR_MOD(MAIN), "The Firmware rev is %d.%d.%d.%d",
        fwRevInfoInRam.softwareRevByte0,
        fwRevInfoInRam.softwareRevByte1,
        fwRevInfoInRam.softwareRevByte2,
        fwRevInfoInRam.softwareRevByte3);
#endif
#ifdef SLIM_BTC_ONLY
        ret = app_init_btc();
#else
        ret = app_init();
#endif

    }
    if (!ret){
#if defined(_AUTO_TEST_)
        AUTO_TEST_SEND("BT Init ok.");
#endif
        while(1)
        {
            osEvent evt;
#ifndef __POWERKEY_CTRL_ONOFF_ONLY__
            osSignalClear (main_thread_tid, 0x0f);
#endif
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
            /* An IRQ may request protection during app_init, before the
             * normal main wait loop or while the old signal is cleared. */
            if (pmu_ntt_protection_shutdown_is_pending())
            {
                sys_case = 1;
                break;
            }
#endif
            //wait any signal
            evt = osSignalWait(0x0, osWaitForever);

            //get role from signal value
            if(evt.status == osEventSignal)
            {
                if(evt.value.signals & 0x04)
                {
                    sys_case = 1;
                    break;
                }
                else if(evt.value.signals & 0x08)
                {
                    sys_case = 2;
                    break;
                }
            }else{
                sys_case = 1;
                break;
            }
         }
    }
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
    {
        sys_case = 1;
        if (g_ntt_protection_reason == NTT_PROTECT_LOW_VOLTAGE)
        {
            /* Restore the legacy 4s role-handover grace period. The
             * protection latch stays set throughout the wait. Do not
             * bypass app_deinit: it disconnects BT and plays POWER_OFF. */
            ntt_low_voltage_shutdown_wait(ret == 0);
            TR_INFO(TR_MOD(MAIN), "[NTT_PROTECT] LOW_VOLTAGE grace complete -> normal deinit");
        }
        /* Both protection reasons continue through normal deinit. */
    }
#endif
    system_shutdown_wdt_config(10);
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    // Sample the existing charger settings before the normal deinit sequence.
    bool ntt_icp1205_diag_started = false;
    if ((sys_case == 1 || sys_case == 0) &&
        pmu_ntt_case_closed_latch_get() && !app_is_dut_timeout_shutdown())
    {
        ntt_icp1205_shutdown_diag(false);
        ntt_icp1205_diag_started = true;
    }
#endif
#ifdef SLIM_BTC_ONLY
    app_deinit_btc(ret);
#else
    app_deinit(ret);
#endif
    system_power_off_callback(sys_case);

    /*
    * OTA reboot uses HAL_SW_BOOTMODE_ENTER_HIDE_BOOT.
    * The POWER_OFF prompt starts during app_deinit(), but the original
    * reset path reaches pmu_reboot before the prompt is completed.
    */
    if ((sys_case == 2) &&
        (hal_sw_bootmode_get() &
        HAL_SW_BOOTMODE_ENTER_HIDE_BOOT))
    {
        TR_INFO(TR_MOD(MAIN),
                "[NTT_OTA] wait power-off prompt before reboot");

        osDelay(500);
    }

    TR_INFO(TR_MOD(MAIN), "byebye~~~ %d\n", sys_case);

#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
    {
        /* Protection always wins over the case-open -> reboot policy,
         * including a trip received while deinit was running. */
        ntt_protection_force_poweroff();
        return 0;
    }
#endif
    if ((sys_case == 1) || (sys_case == 0))
    {
        bool case_latch = pmu_ntt_case_closed_latch_get();
        bool dut_timeout_shutdown = app_is_dut_timeout_shutdown();

        TR_INFO(TR_MOD(MAIN),"[NTT_SHUTDOWN_CHECK] final latch=%d sys_case=%d",case_latch, sys_case);

        // DUT idle shutdown must not be redirected to the case-open reboot path.
        if (case_latch == 0 && !dut_timeout_shutdown)
        {
            TR_INFO(TR_MOD(MAIN),"[NTT_SHUTDOWN_CHECK] CASE OPEN -> redirect shutdown to reset");

            sys_case = 2;
            goto system_reset;
        }

        if (dut_timeout_shutdown)
        {
            TR_INFO(TR_MOD(MAIN), "[DUT_IDLE] bypass case-open reboot, power off");
        }

        TR_INFO(TR_MOD(MAIN), "shutdown\n");

#if defined(_AUTO_TEST_)
        AUTO_TEST_SEND("System shutdown.");
        osDelay(50);
#endif

        hal_sw_bootmode_clear(HAL_SW_BOOTMODE_REBOOT);

#ifdef BESUI_TWS_EN
        if ((uicom.ship_mode_flag) &&
            (app_shipmode_gpio_cfg.pin != HAL_IOMUX_PIN_NUM))
        {
            TR_INFO(TR_MOD(MAIN), "ship mode\n");
            hal_gpio_pin_set_dir(
                (enum HAL_GPIO_PIN_T)app_shipmode_gpio_cfg.pin,
                HAL_GPIO_DIR_OUT,
                1);
            osDelay(200);
        }
#endif

        // Read-only charger snapshot after deinit, before the PMU powers off.
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
        if (case_latch && !dut_timeout_shutdown)
        {
            if (!ntt_icp1205_diag_started)
            {
                ntt_icp1205_shutdown_diag(false);
            }
            ntt_icp1205_shutdown_diag(true);
        }
#endif
        pmu_shutdown();
    }
    else if (sys_case == 2)
    {
    system_reset:

        TR_INFO(TR_MOD(MAIN), "reset\n");

#if defined(_AUTO_TEST_)
        AUTO_TEST_SEND("System reset.");
        osDelay(50);
#endif
        pmu_reboot();
    }

#endif // !FPGA

    return 0;
}

#if RTT_APP_SUPPORT
static void main_thread(void const *argument)
{
    main_enter();
}

osThreadDef(main_thread, osPriorityBelowNormal, 1, 3072, "main_thread");
void board_start_main_thread(void)
{
    osThreadCreate(osThread(main_thread), NULL);
}

int main(void)
{
    board_start_main_thread();
    return 0;
}
#endif

WEAK void app_reset_gpio_status(void)
{

}

WEAK void system_power_on_callback(void)
{

}

WEAK void system_power_off_callback(uint8_t sys_case)
{

}
