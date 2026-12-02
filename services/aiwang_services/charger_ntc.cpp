/*
 * charge_ntc.cpp
 *
 *  Created on: 2025年12月25日
 *      Author: zhangyijun
 */
#include <stdio.h>
#include <string.h>
#include "cmsis_os.h"
#include "cmsis.h"
#include "cqueue.h"
#include "pmu.h"
#include "app_battery.h"
#include "apps.h"
#include "hal_iomux_best1306p.h"
#include "plat_addr_map_best1306p.h"
#include "hal_gpio.h"
#include "hal_trace.h"
#include "charger_ntc.h"

#define GOC_NTC_DEBUG_ENABLE 0

#undef printf
#undef DBGPRINT

#if GOC_NTC_DEBUG_ENABLE
#define printf(fmt, ...) \
    hal_trace_printf(0, "[goc-ntc] " fmt, ##__VA_ARGS__)
#define DBGPRINT(fmt, ...) \
    hal_trace_printf(2, "[goc-ntc] " fmt, ##__VA_ARGS__)
#else
#define printf(fmt, ...) do {} while (0)
#define DBGPRINT(fmt, ...) do {} while (0)
#endif

#define NTC_SHAKE_CNT               5
#define NTC_TYPE_CHARGER_STOP       1
#define NTC_TYPE_CHARGER_20MA       2
#define NTC_TYPE_CHARGER_80MA       3
#define NTC_TYPE_POWEROFF           4

#define NTC_TEMPERATURE_45          5
#define NTC_TEMPERATURE_00          6
#define NTC_TEMPERATURE_VALID       7

#define NTC_IOMUX_GPIO_15             (HAL_IOMUX_PIN_P1_5)  //outPut

//Charge Box unit:mv
const uint16_t ntc_temp_tab[]={
	  927,//400,//439,//400,  //45°
	  620,  //41°
	  1040, //4°
	  1066 //1100,//1050,//1000//,1080  //1100  //0°
};

osTimerId aw_ntc_open_process_timer = NULL;
static void aw_ntc_detect_timehandler(void const *param);
static bool ntc_init_start = false;

osTimerDef (AW_NTC_TIMER_NAME, (void (*)(void const *))aw_ntc_detect_timehandler);

void aw_ntc_detect_volt_timer_onoff(bool timer_en)
{
	DBGPRINT("%s timer_en %d ", __func__, timer_en);
    if(ntc_init_start == false)
	{
		return;
	}

	if(aw_ntc_open_process_timer == NULL)
	{
		aw_ntc_open_process_timer = osTimerCreate(osTimer(AW_NTC_TIMER_NAME), osTimerOnce, NULL);
	}

	if(timer_en)
	{
		osTimerStart(aw_ntc_open_process_timer, 2000); //10*1000ms
	}
	else
	{
		osTimerStop(aw_ntc_open_process_timer);
	}
}

static void aw_ntc_detect_timehandler(void const *param)
{
	DBGPRINT("%s ", __func__);
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
    if (pmu_ntt_protection_shutdown_is_pending())
        return;
#endif
    ntc_capture_start();
    aw_ntc_detect_volt_timer_onoff(true);
}

void aw_ntc_detect_init(void)
{
	DBGPRINT("%s ", __func__);
	struct HAL_IOMUX_PIN_FUNCTION_MAP pinmux_ntc[] = {
        {HAL_IOMUX_PIN_P1_5, HAL_IOMUX_FUNC_AS_GPIO, HAL_IOMUX_PIN_VOLTAGE_VIO, HAL_IOMUX_PIN_PULLUP_ENABLE},
    };
    hal_iomux_init(pinmux_ntc, ARRAY_SIZE(pinmux_ntc));
    ntc_capture_open();
	ntc_init_start = true;
    aw_ntc_detect_volt_timer_onoff(true);
}


void aw_ntc_detect_process(uint16_t ad_volt)
{

    DBGPRINT("%s ntc_volt = %d", __func__, ad_volt);
    uint8_t ntc_current_type = 0;
    static uint8_t ntc_type  = 0;
    static uint8_t ntc_pre_type  = 0;
    static uint8_t shake_buf = 0;
    static bool ntc_start_process = false;

   if (ad_volt <= ntc_temp_tab[0]) {
	   ntc_current_type = NTC_TEMPERATURE_00;
   } else if (ad_volt >= ntc_temp_tab[3]) {
	   ntc_current_type = NTC_TEMPERATURE_45;
   } else {
	   ntc_current_type = NTC_TEMPERATURE_VALID;
   }

   if(ntc_current_type != ntc_pre_type)
   {
	   ntc_pre_type = ntc_current_type;
   }
   else
   {
	   shake_buf ++;
	   if(ntc_pre_type != ntc_type)
	   {
		   if(shake_buf >= NTC_SHAKE_CNT)
		   {
			   shake_buf = 0;
			   ntc_type = ntc_current_type;
			   ntc_start_process = true;
			   DBGPRINT("%s ntc_type = %d", __func__, ntc_type);
		   }
	   }
   }
    if(ntc_start_process == true)
    {
        ntc_start_process = false;
        if(ntc_type == NTC_TEMPERATURE_45 || ntc_type == NTC_TEMPERATURE_00)
        {
#if defined(CHIP_BEST1306P) && defined(SUPPORT_SINGLE_WIRE_COM)
            /* NTC runs from the GPADC callback. The shared request sets
             * the PMU latch first and signals the main thread safely. */
            TR_INFO(2, "[NTT_PROTECT] NTC trip adc=%u type=%u", ad_volt, ntc_type);
            app_shutdown_for_protection(NTT_PROTECT_TEMPERATURE, ad_volt);
#else
            printf("%s temp too high/low, poweroff!!!", __func__);
            app_shutdown();
#endif
        }
    }
}



