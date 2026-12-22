/*
 * Project configuration for Artery's AT32F403A/407 peripheral library.
 * Only the modules the rebuild uses are enabled. The crystal on the main
 * board is 8.000 MHz (FINDINGS "The main board", X1).
 */
#ifndef __AT32F403A_407_CONF_H
#define __AT32F403A_407_CONF_H

#define HEXT_VALUE           ((uint32_t)8000000)
#define HEXT_STARTUP_TIMEOUT ((uint16_t)0x3000)
#define HICK_VALUE           ((uint32_t)8000000)
#define LEXT_VALUE           ((uint32_t)32768)

#define CRM_MODULE_ENABLED
#define TMR_MODULE_ENABLED
#define GPIO_MODULE_ENABLED
#define USART_MODULE_ENABLED
#define ADC_MODULE_ENABLED
#define DEBUG_MODULE_ENABLED
#define MISC_MODULE_ENABLED
#define USB_MODULE_ENABLED
/* The flash driver is not part of keyboard images before M7 (SAFETY 19b):
 * only the guard probes enable it. */
#ifdef PROBE_FLASH_DRIVER
#define FLASH_MODULE_ENABLED
#endif

#ifdef CRM_MODULE_ENABLED
#include "at32f403a_407_crm.h"
#endif
#ifdef TMR_MODULE_ENABLED
#include "at32f403a_407_tmr.h"
#endif
#ifdef GPIO_MODULE_ENABLED
#include "at32f403a_407_gpio.h"
#endif
#ifdef USART_MODULE_ENABLED
#include "at32f403a_407_usart.h"
#endif
#ifdef ADC_MODULE_ENABLED
#include "at32f403a_407_adc.h"
#endif
#ifdef DEBUG_MODULE_ENABLED
#include "at32f403a_407_debug.h"
#endif
#ifdef FLASH_MODULE_ENABLED
#include "at32f403a_407_flash.h"
#endif
#ifdef MISC_MODULE_ENABLED
#include "at32f403a_407_misc.h"
#endif
#ifdef USB_MODULE_ENABLED
#include "at32f403a_407_usb.h"
#endif

#endif
