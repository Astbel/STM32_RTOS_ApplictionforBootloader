/*
 * app_ota.c
 *
 *  Created on: 03-Jan-2026
 *      Author: arunrawat
 */


#include "flash_layout.h"
#include "main.h"
#include "app_ota.h"
#include "flash_operations.h"
#include "UartRingbuffer_multi.h"
#include <string.h>

#define OTA_FLAG_START     1
#define APP_HEADER_SECTOR  FLASH_SECTOR_2

#define ISP_HEAD  0xA5
#define ISP_HDR_LEN 6
#define ISP_PAYLOAD_MAX 256

#define ISP_CMD_ENABLE  0x01
#define ISP_CMD_DISABLE 0x02
#define ISP_CMD_START   0x10
#define ISP_CMD_DATA    0x11
#define ISP_CMD_APPLY   0x12

#define ISP_ACK  0x79
#define ISP_NACK 0x1F

#define ISP_ERR_START_DISABLED 0xE0
#define ISP_ERR_START_LEN      0xE1
#define ISP_ERR_START_MAGIC    0xE2
#define ISP_ERR_START_SIZE     0xE3
#define ISP_ERR_START_ERASE    0xE4
#define ISP_ERR_START_WRITE    0xE5
#define ISP_ERR_DATA_STATE     0xE6
#define ISP_ERR_DATA_LEN       0xE7
#define ISP_ERR_DATA_WRITE     0xE8
#define ISP_ERR_DATA_FINALCRC  0xE9
#define ISP_ERR_APPLY_STATE    0xEA
#define ISP_ERR_CRC16          0xF1
#define ISP_ERR_PARSE_OVERSIZE 0xF2
#define ISP_ERR_PARSE_DISABLED 0xF3

typedef struct
{
    uint8_t head;
    uint8_t cmd;
    uint32_t len;
} isp_pkt_hdr_t;

typedef struct
{
    uint8_t enabled;
    uint8_t started;
    uint8_t ready;
    uint32_t expected_size;
    uint32_t received;
    uint32_t expected_crc;
    uint32_t running_crc;
} isp_state_t;

static uint32_t flash_buffer[5];
static isp_state_t g_isp;

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for (uint32_t j = 0; j < 8; j++)
        {
            if (crc & 1)
                crc = (crc >> 1) ^ 0xEDB88320;
            else
                crc >>= 1;
        }
    }
    return crc;
}

static uint32_t crc32_finalize(uint32_t crc)
{
    return crc ^ 0xFFFFFFFF;
}

static int ota_write_download_header(const ota_image_hdr_t *hdr)
{
    return flash_write_buffer(DL_START_ADDR, (const uint8_t *)hdr, sizeof(ota_image_hdr_t));
}

static void isp_send_status(UART_HandleTypeDef *huart, uint8_t code)
{
    if (huart == NULL)
        return;
    HAL_UART_Transmit(huart, &code, 1, 1000);
}

static void isp_send_error(UART_HandleTypeDef *huart, uint8_t err)
{
    if (huart == NULL)
        return;
    uint8_t resp[2] = {ISP_NACK, err};
    HAL_UART_Transmit(huart, resp, sizeof(resp), 1000);
}

static int isp_recv_exact(UART_HandleTypeDef *huart, uint8_t *buf, uint32_t len, uint32_t timeout)
{
    return (HAL_UART_Receive(huart, buf, len, timeout) == HAL_OK) ? 0 : -1;
}

static int isp_recv_header_bytes(UART_HandleTypeDef *huart, uint8_t *hdr_bytes, isp_pkt_hdr_t *hdr)
{
    if (isp_recv_exact(huart, hdr_bytes, ISP_HDR_LEN, 5000) != 0)
        return -1;
    hdr->head = hdr_bytes[0];
    hdr->cmd  = hdr_bytes[1];
    hdr->len  = ((uint32_t)hdr_bytes[2]) |
                ((uint32_t)hdr_bytes[3] << 8) |
                ((uint32_t)hdr_bytes[4] << 16) |
                ((uint32_t)hdr_bytes[5] << 24);
    if (hdr->head != ISP_HEAD)
        return -2;
    return 0;
}

static uint16_t crc16_update(uint16_t crc, const uint8_t *data, uint32_t len)
{
    // CRC-16/IBM (poly 0xA001, init 0xFFFF)
    for (uint32_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for (uint32_t j = 0; j < 8; j++)
        {
            if (crc & 1)
                crc = (crc >> 1) ^ 0xA001;
            else
                crc >>= 1;
        }
    }
    return crc;
}

typedef enum
{
    ISP_RX_HEAD = 0,
    ISP_RX_CMD,
    ISP_RX_LEN0,
    ISP_RX_LEN1,
    ISP_RX_LEN2,
    ISP_RX_LEN3,
    ISP_RX_PAYLOAD,
    ISP_RX_CRC0,
    ISP_RX_CRC1,
    ISP_RX_DISCARD,
} isp_rx_state_t;

static isp_rx_state_t s_rx_state = ISP_RX_HEAD;
static isp_pkt_hdr_t s_rx_hdr;
static uint32_t s_rx_len = 0;
static uint32_t s_rx_remaining = 0;
static uint32_t s_rx_discard_remaining = 0;
static uint16_t s_rx_crc_calc = 0xFFFF;
static uint16_t s_rx_crc = 0;
static uint8_t s_rx_payload[ISP_PAYLOAD_MAX];
static uint32_t s_rx_payload_index = 0;

static void isp_rx_reset(void)
{
    s_rx_state = ISP_RX_HEAD;
    s_rx_len = 0;
    s_rx_remaining = 0;
    s_rx_discard_remaining = 0;
    s_rx_crc_calc = 0xFFFF;
    s_rx_crc = 0;
    s_rx_payload_index = 0;
    memset(&s_rx_hdr, 0, sizeof(s_rx_hdr));
}

void app_isp_listen_start(UART_HandleTypeDef *huart)
{
    if (huart == NULL)
        return;
    isp_rx_reset();
    Ringbuf_init();
}

void app_isp_listen_stop(UART_HandleTypeDef *huart)
{
    if (huart == NULL)
        return;
    __HAL_UART_DISABLE_IT(huart, UART_IT_RXNE);
    __HAL_UART_DISABLE_IT(huart, UART_IT_ERR);
    Uart_flush(huart);
}

static void isp_handle_packet(UART_HandleTypeDef *huart, const isp_pkt_hdr_t *hdr, const uint8_t *payload)
{
    switch (hdr->cmd)
    {
        case ISP_CMD_ENABLE:
            if (hdr->len != 0)
            {
                isp_send_status(huart, ISP_NACK);
                return;
            }
            g_isp.enabled = 1;
            isp_send_status(huart, ISP_ACK);
            return;

        case ISP_CMD_DISABLE:
            if (hdr->len != 0)
            {
                isp_send_status(huart, ISP_NACK);
                return;
            }
            g_isp.enabled = 0;
            g_isp.started = 0;
            g_isp.ready = 0;
            g_isp.received = 0;
            isp_send_status(huart, ISP_ACK);
            return;

        case ISP_CMD_START:
        {
            if (!g_isp.enabled)
            {
                isp_send_error(huart, ISP_ERR_START_DISABLED);
                return;
            }
            if (hdr->len != sizeof(ota_image_hdr_t))
            {
                isp_send_error(huart, ISP_ERR_START_LEN);
                return;
            }
            ota_image_hdr_t oh;
            memcpy(&oh, payload, sizeof(oh));
            if (oh.magic != 0xABCDEFAB)
            {
                isp_send_error(huart, ISP_ERR_START_MAGIC);
                return;
            }
            if (oh.image_size == 0 ||
                oh.image_size > (DL_MAX_SIZE - sizeof(ota_image_hdr_t)))
            {
                isp_send_error(huart, ISP_ERR_START_SIZE);
                return;
            }

            HAL_FLASH_Unlock();
            if (flash_erase_download() != 0)
            {
                HAL_FLASH_Lock();
                isp_send_error(huart, ISP_ERR_START_ERASE);
                return;
            }
            if (ota_write_download_header(&oh) != 0)
            {
                HAL_FLASH_Lock();
                isp_send_error(huart, ISP_ERR_START_WRITE);
                return;
            }
            HAL_FLASH_Lock();

            g_isp.expected_size = oh.image_size;
            g_isp.expected_crc = oh.crc;
            g_isp.received = 0;
            g_isp.running_crc = 0xFFFFFFFF;
            g_isp.started = 1;
            g_isp.ready = 0;
            isp_send_status(huart, ISP_ACK);
            return;
        }

        case ISP_CMD_DATA:
        {
            if (!g_isp.enabled || !g_isp.started || hdr->len == 0)
            {
                isp_send_error(huart, ISP_ERR_DATA_STATE);
                return;
            }
            if (hdr->len > ISP_PAYLOAD_MAX || (g_isp.received + hdr->len) > g_isp.expected_size)
            {
                isp_send_error(huart, ISP_ERR_DATA_LEN);
                return;
            }

            uint32_t addr = DL_START_ADDR + sizeof(ota_image_hdr_t) + g_isp.received;
            HAL_FLASH_Unlock();
            if (flash_write_buffer(addr, payload, hdr->len) != 0)
            {
                HAL_FLASH_Lock();
                isp_send_error(huart, ISP_ERR_DATA_WRITE);
                return;
            }
            HAL_FLASH_Lock();

            g_isp.running_crc = crc32_update(g_isp.running_crc, payload, hdr->len);
            g_isp.received += hdr->len;

            if (g_isp.received == g_isp.expected_size)
            {
                uint32_t final_crc = crc32_finalize(g_isp.running_crc);
                g_isp.ready = (final_crc == g_isp.expected_crc) ? 1 : 0;
                if (!g_isp.ready)
                {
                    isp_send_error(huart, ISP_ERR_DATA_FINALCRC);
                    return;
                }
            }

            isp_send_status(huart, ISP_ACK);
            return;
        }

        case ISP_CMD_APPLY:
            if (!g_isp.enabled || !g_isp.started || !g_isp.ready || g_isp.received != g_isp.expected_size)
            {
                isp_send_error(huart, ISP_ERR_APPLY_STATE);
                return;
            }
            isp_send_status(huart, ISP_ACK);
            enable_ota_request();
            return;

        default:
            isp_send_status(huart, ISP_NACK);
            return;
    }
}

static void isp_rx_feed_byte(UART_HandleTypeDef *huart, uint8_t b)
{
    switch (s_rx_state)
    {
        case ISP_RX_HEAD:
            if (b == ISP_HEAD)
            {
                s_rx_hdr.head = b;
                s_rx_crc_calc = 0xFFFF;
                s_rx_crc_calc = crc16_update(s_rx_crc_calc, &b, 1);
                s_rx_state = ISP_RX_CMD;
            }
            break;

        case ISP_RX_CMD:
            s_rx_hdr.cmd = b;
            s_rx_crc_calc = crc16_update(s_rx_crc_calc, &b, 1);
            s_rx_state = ISP_RX_LEN0;
            s_rx_len = 0;
            break;

        case ISP_RX_LEN0:
        case ISP_RX_LEN1:
        case ISP_RX_LEN2:
        case ISP_RX_LEN3:
        {
            uint8_t idx = (uint8_t)(s_rx_state - ISP_RX_LEN0);
            s_rx_len |= ((uint32_t)b << (8U * idx));
            s_rx_crc_calc = crc16_update(s_rx_crc_calc, &b, 1);
            if (idx == 3)
            {
                s_rx_hdr.len = s_rx_len;
                s_rx_remaining = s_rx_len;

                if (s_rx_remaining > ISP_PAYLOAD_MAX)
                {
                    s_rx_discard_remaining = s_rx_remaining + 2;
                    isp_send_error(huart, ISP_ERR_PARSE_OVERSIZE);
                    s_rx_state = ISP_RX_DISCARD;
                    break;
                }

                if (!g_isp.enabled && s_rx_hdr.cmd != ISP_CMD_ENABLE && s_rx_hdr.cmd != ISP_CMD_DISABLE)
                {
                    s_rx_discard_remaining = s_rx_remaining + 2;
                    isp_send_error(huart, ISP_ERR_PARSE_DISABLED);
                    s_rx_state = ISP_RX_DISCARD;
                    break;
                }

                if (s_rx_remaining > 0)
                {
                    s_rx_payload_index = 0;
                    s_rx_state = ISP_RX_PAYLOAD;
                }
                else
                {
                    s_rx_state = ISP_RX_CRC0;
                }
            }
            else
            {
                s_rx_state = (isp_rx_state_t)(s_rx_state + 1);
            }
            break;
        }

        case ISP_RX_PAYLOAD:
            s_rx_crc_calc = crc16_update(s_rx_crc_calc, &b, 1);
            if (s_rx_payload_index < ISP_PAYLOAD_MAX)
                s_rx_payload[s_rx_payload_index++] = b;
            if (s_rx_remaining)
                s_rx_remaining--;
            if (s_rx_remaining == 0)
                s_rx_state = ISP_RX_CRC0;
            break;

        case ISP_RX_CRC0:
            s_rx_crc = b;
            s_rx_state = ISP_RX_CRC1;
            break;

        case ISP_RX_CRC1:
            s_rx_crc |= ((uint16_t)b << 8);
            if (s_rx_crc == s_rx_crc_calc)
            {
                isp_handle_packet(huart, &s_rx_hdr, s_rx_payload);
            }
            else
            {
                isp_send_error(huart, ISP_ERR_CRC16);
            }
            isp_rx_reset();
            break;

        case ISP_RX_DISCARD:
            if (s_rx_discard_remaining)
                s_rx_discard_remaining--;
            if (s_rx_discard_remaining == 0)
                isp_rx_reset();
            break;

        default:
            isp_rx_reset();
            break;
    }
}

void app_isp_poll(UART_HandleTypeDef *huart)
{
    if (huart == NULL)
        return;
    while (IsDataAvailable(huart) > 0)
    {
        int c = Uart_read(huart);
        if (c < 0)
            break;
        isp_rx_feed_byte(huart, (uint8_t)c);
    }
}

uint8_t app_isp_is_enabled(void)
{
    return g_isp.enabled;
}

int app_isp_run(UART_HandleTypeDef *huart)
{
    isp_state_t st = {0};
    isp_pkt_hdr_t ph;
    uint8_t buf[256];
    uint16_t rx_crc = 0;
    uint8_t hdr_bytes[ISP_HDR_LEN];

    for (;;)
    {
        if (isp_recv_header_bytes(huart, hdr_bytes, &ph) != 0)
            continue;

        if (ph.len > sizeof(buf) && ph.cmd != ISP_CMD_DATA)
        {
            isp_send_status(huart, ISP_NACK);
            continue;
        }

        switch (ph.cmd)
        {
            case ISP_CMD_ENABLE:
                if (isp_recv_exact(huart, (uint8_t *)&rx_crc, sizeof(uint16_t), 5000) != 0)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                if (crc16_update(0xFFFF, hdr_bytes, ISP_HDR_LEN) != rx_crc)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                st.enabled = 1;
                isp_send_status(huart, ISP_ACK);
                break;

            case ISP_CMD_DISABLE:
                if (isp_recv_exact(huart, (uint8_t *)&rx_crc, sizeof(uint16_t), 5000) != 0)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                if (crc16_update(0xFFFF, hdr_bytes, ISP_HDR_LEN) != rx_crc)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                st.enabled = 0;
                st.started = 0;
                st.ready = 0;
                st.received = 0;
                isp_send_status(huart, ISP_ACK);
                return 0;

            case ISP_CMD_START:
            {
                if (!st.enabled || ph.len != sizeof(ota_image_hdr_t))
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                if (isp_recv_exact(huart, buf, ph.len, 5000) != 0)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                if (isp_recv_exact(huart, (uint8_t *)&rx_crc, sizeof(uint16_t), 5000) != 0)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                uint16_t crc = crc16_update(0xFFFF, hdr_bytes, ISP_HDR_LEN);
                crc = crc16_update(crc, buf, ph.len);
                if (crc != rx_crc)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                ota_image_hdr_t hdr;
                memcpy(&hdr, buf, sizeof(hdr));

                if (hdr.magic != 0xABCDEFAB ||
                    hdr.image_size == 0 ||
                    hdr.image_size > (DL_MAX_SIZE - sizeof(ota_image_hdr_t)))
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                HAL_FLASH_Unlock();
                if (flash_erase_download() != 0)
                {
                    HAL_FLASH_Lock();
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                if (ota_write_download_header(&hdr) != 0)
                {
                    HAL_FLASH_Lock();
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                HAL_FLASH_Lock();

                st.expected_size = hdr.image_size;
                st.expected_crc = hdr.crc;
                st.received = 0;
                st.running_crc = 0xFFFFFFFF;
                st.started = 1;
                st.ready = 0;
                isp_send_status(huart, ISP_ACK);
                break;
            }

            case ISP_CMD_DATA:
            {
                if (!st.enabled || !st.started || ph.len == 0)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                uint32_t remaining = ph.len;
                uint32_t addr = DL_START_ADDR + sizeof(ota_image_hdr_t) + st.received;
                uint16_t crc = crc16_update(0xFFFF, hdr_bytes, ISP_HDR_LEN);
                int error = 0;

                if (ph.len > st.expected_size - st.received)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                while (remaining)
                {
                    uint32_t chunk = (remaining > sizeof(buf)) ? sizeof(buf) : remaining;
                    if (isp_recv_exact(huart, buf, chunk, 5000) != 0)
                    {
                        isp_send_status(huart, ISP_NACK);
                        error = 1;
                        break;
                    }
                    crc = crc16_update(crc, buf, chunk);

                    HAL_FLASH_Unlock();
                    if (flash_write_buffer(addr, buf, chunk) != 0)
                    {
                        HAL_FLASH_Lock();
                        isp_send_status(huart, ISP_NACK);
                        error = 1;
                        break;
                    }
                    HAL_FLASH_Lock();

                    st.running_crc = crc32_update(st.running_crc, buf, chunk);
                    st.received += chunk;
                    addr += chunk;
                    remaining -= chunk;
                }

                if (error)
                    break;

                if (isp_recv_exact(huart, (uint8_t *)&rx_crc, sizeof(uint16_t), 5000) != 0)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                if (crc != rx_crc)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                if (st.received > st.expected_size)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }

                if (st.received == st.expected_size)
                {
                    uint32_t final_crc = crc32_finalize(st.running_crc);
                    st.ready = (final_crc == st.expected_crc) ? 1 : 0;
                }

                isp_send_status(huart, ISP_ACK);
                break;
            }

            case ISP_CMD_APPLY:
                if (!st.enabled || !st.started || !st.ready || st.received != st.expected_size)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                if (isp_recv_exact(huart, (uint8_t *)&rx_crc, sizeof(uint16_t), 5000) != 0)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                if (crc16_update(0xFFFF, hdr_bytes, ISP_HDR_LEN) != rx_crc)
                {
                    isp_send_status(huart, ISP_NACK);
                    break;
                }
                isp_send_status(huart, ISP_ACK);
                enable_ota_request();
                break;

            default:
                isp_send_status(huart, ISP_NACK);
                break;
        }
    }
}

void enable_ota_request(void)
{
    HAL_FLASH_Unlock();

    flash_read_sector(APP_HEADER_ADDR, flash_buffer);

    /* Update only first word */
    flash_buffer[0] = OTA_FLAG_START;

    flash_erase_sector(APP_HEADER_SECTOR);
    flash_write_sector(APP_HEADER_ADDR, flash_buffer);

    HAL_FLASH_Lock();
    NVIC_SystemReset();
}
