/*
 * flash_operations.h
 *
 *  Created on: 03-Jan-2026
 *      Author: arunrawat
 */

#ifndef INC_FLASH_OPERATIONS_H_
#define INC_FLASH_OPERATIONS_H_

#include <stdint.h>

void flash_read_sector(uint32_t sector_start_addr, uint32_t *buffer);
void flash_erase_sector(uint32_t sector_number);
void flash_write_sector(uint32_t sector_start_addr, uint32_t *buffer);
uint32_t flash_erase_download(void);
int flash_write_buffer(uint32_t addr, const uint8_t *data, uint32_t len);



#endif /* INC_FLASH_OPERATIONS_H_ */
