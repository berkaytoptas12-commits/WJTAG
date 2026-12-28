#ifndef REBOOT_H
#define REBOOT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "jtag_bus.h"

static inline void reboot(void)
{
    // Never leave an FPGA half programmed. Afterwards, keep the result on
    // the display for a while.
    if (jtag_bus_critical()) {
        fprintf(stderr, "Restart postponed: FPGA programming in progress.\n");
        while (jtag_bus_critical())
            vTaskDelay(pdMS_TO_TICKS(200));
        vTaskDelay(pdMS_TO_TICKS(60000));
    }
    fflush(stdout);
    fflush(stderr);
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();      // Does not return.
}

#ifdef __cplusplus
}
#endif

#endif // REBOOT_H
