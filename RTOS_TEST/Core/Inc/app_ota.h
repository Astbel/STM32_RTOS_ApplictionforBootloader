/*
 * app_ota.h
 *
 *  Created on: 03-Jan-2026
 *      Author: arunrawat
 */

#ifndef INC_APP_OTA_H_
#define INC_APP_OTA_H_

#include "stm32f4xx_hal.h"

typedef struct
{
    uint32_t magic;
    uint32_t image_size;
    uint32_t crc;
    uint32_t version;
} ota_image_hdr_t;

void app_isp_listen_start(UART_HandleTypeDef *huart);
void app_isp_listen_stop(UART_HandleTypeDef *huart);
void app_isp_poll(UART_HandleTypeDef *huart);
uint8_t app_isp_is_enabled(void);
void enable_ota_request(void);

#endif /* INC_APP_OTA_H_ */
