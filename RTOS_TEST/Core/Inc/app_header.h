/**
 * @file app_header.h
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2026-01-16
 * 
 * @copyright Copyright (c) 2026
 * 
 */

#ifndef INC_APP_HEADER_H__
#define INC_APP_HEADER_H__

#include "flash_layout.h"

typedef struct 
{
    uint32_t ota_flag;
    uint32_t magic;
    uint32_t version;
    uint32_t crc;     //CRC32 of the application
    uint32_t size;    //Size of the application in bytes
}app_header_t;



#endif /* INC_APP_HEADER_H_ */

