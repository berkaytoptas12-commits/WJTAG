/*
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef WEB_UI_H
#define WEB_UI_H

#include "esp_err.h"

// Web page and API of the FPGA programmer, on port 80.
esp_err_t web_ui_start(void);

#endif // WEB_UI_H
