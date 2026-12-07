/*
 * uart_gd32f103.c — USART1 (host serial, CH340 → PA9/PA10) for open-genmitsu.
 *
 * USART1 on APB2 (72 MHz). 115200 8N1. PA9 = TX (AF push-pull 50 MHz),
 * PA10 = RX (input pull-up). This is the same port the vendor firmware and
 * tools/bench/usb_probe.py use, so the banner is readable on the bench link.
 *
 * Part of open-genmitsu. GPLv3.
 */
#include "gd32f103.h"

extern uint32_t SystemCoreClock;

void uart1_init(uint32_t baud)
{
  /* Peripheral clocks: GPIOA + USART1 (both on APB2). */
  RCC_APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_USART1EN;

  /* PA9 = USART1_TX: AF push-pull 50 MHz. Pin 9 -> CRH nibble [7:4] = 0xB
     (MODE=11 output 50 MHz, CNF=10 alternate-function push-pull). */
  GPIOA_CRH = (GPIOA_CRH & ~(0xFUL << 4)) | (0xBUL << 4);
  /* PA10 = USART1_RX: input with pull-up. Pin 10 -> CRH nibble [11:8] = 0x8
     (MODE=00 input, CNF=10 pull-up/down); ODR10=1 selects pull-up. */
  GPIOA_CRH = (GPIOA_CRH & ~(0xFUL << 8)) | (0x8UL << 8);
  GPIOA_ODR |= (1UL << 10);

  /* 8N1, transmitter + receiver + USART enable.
     BRR (OVER8=0) = round(APB2 clock / baud) = 72e6/115200 = 625 (0x271). */
  USART1_BRR = (SystemCoreClock + baud / 2) / baud;
  USART1_CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
}

void uart1_send_byte(char c)
{
  while ((USART1_SR & USART_SR_TXE) == 0) { }
  USART1_DR = (uint32_t)c;
}

/* Send a NUL-terminated string; '\n' is emitted as CRLF for clean terminal output. */
void uart1_send_string(const char *s)
{
  while (*s) {
    if (*s == '\n') { uart1_send_byte('\r'); }
    uart1_send_byte(*s++);
  }
  while ((USART1_SR & USART_SR_TC) == 0) { }
}

int uart1_available(void)
{
  return (USART1_SR & USART_SR_RXNE) ? 1 : 0;
}

/* Blocking read of one byte (returns 0-255). */
int uart1_getc(void)
{
  while ((USART1_SR & USART_SR_RXNE) == 0) { }
  return (int)(USART1_DR & 0xFFUL);
}