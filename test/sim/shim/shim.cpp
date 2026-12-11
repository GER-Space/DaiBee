// Host implementations of the ESP-IDF / FreeRTOS shims (see shim/*.h).
#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <thread>
#include <vector>

#include <poll.h>
#include <unistd.h>

#include "driver/uart.h"
#include "freertos/FreeRTOS.h"

int g_uart_fd = -1;

using Clock = std::chrono::steady_clock;
static const Clock::time_point s_start = Clock::now();

TickType_t xTaskGetTickCount()
{
    return static_cast<TickType_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - s_start).count());
}

void vTaskDelay(TickType_t ticks) { std::this_thread::sleep_for(std::chrono::milliseconds(ticks)); }

BaseType_t xTaskCreate(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *)
{
    return pdPASS; // the harness drives poll()/send() itself
}

namespace {
struct Queue {
    size_t                            itemSize;
    size_t                            length;
    std::deque<std::vector<uint8_t>>  items;
};
} // namespace

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize) { return new Queue{itemSize, length, {}}; }

BaseType_t xQueueSend(QueueHandle_t h, const void *item, TickType_t)
{
    auto *q = static_cast<Queue *>(h);
    if (q->items.size() >= q->length) return pdFALSE;
    const auto *p = static_cast<const uint8_t *>(item);
    q->items.emplace_back(p, p + q->itemSize);
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t h, void *item, TickType_t)
{
    auto *q = static_cast<Queue *>(h);
    if (q->items.empty()) return pdFALSE;
    memcpy(item, q->items.front().data(), q->itemSize);
    q->items.pop_front();
    return pdTRUE;
}

esp_err_t uart_driver_install(uart_port_t, int, int, int, void *, int) { return g_uart_fd >= 0 ? ESP_OK : ESP_FAIL; }
esp_err_t uart_param_config(uart_port_t, const uart_config_t *) { return ESP_OK; }
esp_err_t uart_set_pin(uart_port_t, int, int, int, int) { return ESP_OK; }
esp_err_t uart_set_line_inverse(uart_port_t, uint32_t) { return ESP_OK; }

esp_err_t uart_flush_input(uart_port_t)
{
    uint8_t buf[64];
    pollfd  p{g_uart_fd, POLLIN, 0};
    while (poll(&p, 1, 0) > 0 && (p.revents & POLLIN)) {
        if (read(g_uart_fd, buf, sizeof(buf)) <= 0) break;
    }
    return ESP_OK;
}

int uart_write_bytes(uart_port_t, const void *data, size_t len)
{
    const auto *p    = static_cast<const uint8_t *>(data);
    size_t      done = 0;
    while (done < len) {
        ssize_t n = write(g_uart_fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        done += static_cast<size_t>(n);
    }
    return static_cast<int>(done);
}

int uart_read_bytes(uart_port_t, void *buf, uint32_t len, TickType_t ticks)
{
    auto    *p        = static_cast<uint8_t *>(buf);
    uint32_t got      = 0;
    const auto deadline = Clock::now() + std::chrono::milliseconds(ticks);
    while (got < len) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left < 0) left = 0;
        pollfd pfd{g_uart_fd, POLLIN, 0};
        int    r = poll(&pfd, 1, static_cast<int>(left));
        if (r <= 0) break; // timeout
        ssize_t n = read(g_uart_fd, p + got, len - got);
        if (n <= 0) break;
        got += static_cast<uint32_t>(n);
    }
    return static_cast<int>(got);
}
