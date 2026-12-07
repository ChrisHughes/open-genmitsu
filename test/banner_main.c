/*
 * banner_main.c — minimal "boot + banner" test firmware for the GD32 port layer.
 *
 * Purpose: prove the full flash chain with OUR image before any grbl integration —
 *   vendor bootloader (SD) -> our app slot @0x08006800 -> clock init -> USART1 ->
 *   a readable banner + heartbeat. If this prints on tools/bench/usb_probe.py,
 *   the linker/startup/clock/UART all work and the SD onboarding path is proven.
 *
 * Built by `make banner` -> build/banner/firmware.bin (app-region image, the
 * exact artifact a user drops on the SD card as firmware.bin).
 *
 * Part of open-genmitsu. GPLv3.
 */
#include <stdint.h>

#include "gd32f103.h"

extern uint32_t SystemCoreClock;
void uart1_init(uint32_t baud);
void uart1_send_string(const char *s);
void delay_ms(uint32_t ms);

int main(void)
{
  /* Reset_Handler already ran SystemInit: 72 MHz clock, VTOR, 1 ms SysTick. */
  uart1_init(115200);

  uart1_send_string("\r\n=== open-genmitsu port-layer test ===\r\n");
  uart1_send_string("GD32F103 @ 72 MHz  |  USART1 115200 8N1\r\n");
  uart1_send_string("app slot 0x08006800  |  banner-test build\r\n");
  uart1_send_string("If you can read this, the SD flash chain works.\r\n");

  for (;;) {
    delay_ms(500);
    uart1_send_string("alive\r\n");
  }
  return 0; /* not reached */
}