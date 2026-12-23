#ifndef __COMMUNICATION_SVR_H__
#define __COMMUNICATION_SVR_H__

#ifdef __cplusplus
extern "C" {
#endif


typedef void (*communication_receive_func_typedef)(uint8_t *buf, uint8_t len);

void communication_init(void);
int communication_receive_register_callback(communication_receive_func_typedef p);
int communication_send_buf(uint8_t * buf, uint8_t len);
int communication_send_buf_wait(uint8_t *buf, uint8_t len, uint32_t timeout_ms);

void communication_enable_irq(void (* irq_cb)(enum HAL_GPIO_PIN_T pin));

void communication_disable_irq(void);

void communication_stop(void);

void communication_batter1205(void);

#ifdef KNOWLES_UART_DATA
void uart_audio_init();
void uart_audio_deinit();
#endif

#ifdef BESUI_1WIRE_EN
void communication_uart_function_enable(bool enable_flag);
#endif

#ifdef __cplusplus
}
#endif

#endif

