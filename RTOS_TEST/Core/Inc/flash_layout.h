/**
 * @file flash_layout.h
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2026-01-15
 * 
 * @copyright Copyright (c) 2026
 * 
 */

 #ifndef INC_FLASH_LAYOUT_H_
 #define INC_FLASH_LAYOUT_H_

 #define BL_START_ADDR   0x08000000  //32kB

 #define APP_HEADER_ADDR 0x08008000  //16KB

#define APP_START_ADDR      0x0800C000
#define APP_MAX_SIZE        (208 * 1024)

#define DL_START_ADDR       0x08040000
#define DL_MAX_SIZE         (256 * 1024)


 #endif /* INC_FLASH_LAYOUT_H_ */