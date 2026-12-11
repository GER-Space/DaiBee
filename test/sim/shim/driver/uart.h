#pragma once
// Host shim of the ESP-IDF UART driver for the simulator tests: the "UART" is a
// file descriptor (pseudo-terminal) set by the test harness.

#include <cstddef>
#include <cstdint>

#include "freertos/FreeRTOS.h"

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1

typedef int uart_port_t;
#define UART_NUM_1 1
#define UART_PIN_NO_CHANGE (-1)

typedef enum { UART_DATA_8_BITS = 3 } uart_word_length_t;
typedef enum { UART_PARITY_EVEN = 2 } uart_parity_t;
typedef enum { UART_STOP_BITS_2 = 3 } uart_stop_bits_t;
typedef enum { UART_HW_FLOWCTRL_DISABLE = 0 } uart_hw_flowcontrol_t;
typedef enum { UART_SCLK_DEFAULT = 0 } uart_sclk_t;
typedef enum { UART_SIGNAL_RXD_INV = 1 << 2, UART_SIGNAL_TXD_INV = 1 << 6 } uart_signal_inv_t;

typedef struct {
    int                   baud_rate;
    uart_word_length_t    data_bits;
    uart_parity_t         parity;
    uart_stop_bits_t      stop_bits;
    uart_hw_flowcontrol_t flow_ctrl;
    uint8_t               rx_flow_ctrl_thresh;
    uart_sclk_t           source_clk;
    struct {
        uint32_t backup_before_sleep : 1;
    } flags;
} uart_config_t;

extern int g_uart_fd; // set by the harness

esp_err_t uart_driver_install(uart_port_t, int, int, int, void *, int);
esp_err_t uart_param_config(uart_port_t, const uart_config_t *);
esp_err_t uart_set_pin(uart_port_t, int, int, int, int);
esp_err_t uart_set_line_inverse(uart_port_t, uint32_t);
esp_err_t uart_flush_input(uart_port_t);
int       uart_write_bytes(uart_port_t, const void *, size_t);
int       uart_read_bytes(uart_port_t, void *, uint32_t, TickType_t);
