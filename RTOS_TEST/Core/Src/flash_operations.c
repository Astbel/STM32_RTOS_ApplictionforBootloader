/*
 * flash_operations.c
 *
 *  Created on: 03-Jan-2026
 *      Author: arunrawat
 */

#include "main.h"
#include "flash_operations.h"
#include "flash_layout.h"
#include <string.h>

void flash_read_sector(uint32_t sector_start_addr, uint32_t *buffer)
{
    uint32_t *flash_ptr = (uint32_t *)sector_start_addr;

    for (uint32_t i = 0; i < 5; i++)
    {
    	buffer[i] = flash_ptr[i];
    }
}

void flash_erase_sector(uint32_t sector_number)
{
    FLASH_EraseInitTypeDef erase;
    uint32_t error;

    erase.TypeErase    = FLASH_TYPEERASE_SECTORS;
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    erase.Sector       = sector_number;
    erase.NbSectors    = 1;

    HAL_FLASHEx_Erase(&erase, &error);
}

void flash_write_sector(uint32_t sector_start_addr, uint32_t *buffer)
{
    uint32_t addr = sector_start_addr;

    for (uint32_t i = 0; i < 5; i++)
    {
        HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr, buffer[i]);
        addr += 4;
    }
}

uint32_t flash_erase_download(void)
{
    FLASH_EraseInitTypeDef erase;
    uint32_t sector_error = 0xFFFFFFFF;

    erase.TypeErase    = FLASH_TYPEERASE_SECTORS;
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    erase.Sector       = FLASH_SECTOR_6;
    erase.NbSectors    = 2; // S6-S7

    if (HAL_FLASHEx_Erase(&erase, &sector_error) != HAL_OK)
    {
        return (sector_error == 0xFFFFFFFF) ? 1U : sector_error;
    }
    return 0;
}

int flash_write_buffer(uint32_t addr, const uint8_t *data, uint32_t len)
{
    uint32_t i = 0;

    while (i < len)
    {
        uint32_t word = 0xFFFFFFFF;
        uint32_t bytes = (len - i >= 4) ? 4 : (len - i);

        memcpy(&word, &data[i], bytes);
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr, word) != HAL_OK)
            return -1;

        addr += 4;
        i += bytes;
    }

    return 0;
}
