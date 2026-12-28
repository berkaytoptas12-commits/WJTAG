#ifndef CMSIS_DAP_TCP_H
#define CMSIS_DAP_TCP_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "DAP_gpio_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define CMSIS_DAP_TCP_TASK_STACK_SIZE 4096
#define CMSIS_DAP_TCP_TASK_PRIORITY 5

struct cmsis_dap_tcp_config {
    int instance;   // Used for identification in log messages only.
    int port;
    int disable_keepalive;
    int keepalive_timeout;
    struct cmsis_dap_gpio_config gpio;
};

// Start the CMSIS-DAP TCP task. config must not be NULL, and must remain
// valid for the lifetime of the task.
BaseType_t cmsis_dap_tcp_start(const struct cmsis_dap_tcp_config *config,
        const char *task_name, TaskHandle_t *handle);

// Task that runs the TCP server and processes requests and responses.
void cmsis_dap_tcp_task(void* arg);

void cmsis_dap_print_status(FILE *out);

// Lock-protected snapshot of one instance, for status displays.
struct cmsis_dap_tcp_status {
    bool client_connected;
    char client_ip[48];
    int port;
    uint8_t debug_port;     // DAP_PORT_DISABLED / DAP_PORT_SWD / DAP_PORT_JTAG
    uint32_t total_bytes;   // Requests + responses since boot; wraps around.
};

// Returns false if the instance is not running (yet).
bool cmsis_dap_get_status(int instance, struct cmsis_dap_tcp_status *status);

#ifdef __cplusplus
}
#endif

#endif  // CMSIS_DAP_TCP_H
