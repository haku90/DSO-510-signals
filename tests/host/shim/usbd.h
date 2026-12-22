#pragma once
/* Host stand-in for the USB serial port: stream_host.c feeds the bytes and collects what is sent. */
#include <stdint.h>
#include "bytefifo.h"
int usbd_cdc_open(void);
int usbd_configured(void);
bytefifo_t *usbd_cdc_txfifo(void);
uint32_t usbd_cdc_read(uint8_t *p, uint32_t max);
void usbd_cdc_kick(void);
