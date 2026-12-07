/*
  board_init.h — 3018-ProVer-V2 IO bring-up (M1). Configures every board pin
  from board_config.h via the GPIO HAL. Target-only (register access); the
  logical polarity/state mapping ($3/$5/$6 semantics) lives in features/
  (host-testable, lands with grbl integration in M2).

  Part of open-genmitsu. GPLv3.
*/
#ifndef BOARD_INIT_H
#define BOARD_INIT_H

/* Enable port clocks + configure all CNC IO pins: limits/E-stop/probe as
   pull-up inputs; air-assist, step/dir and PWM pins as outputs held LOW.
   Frees PB4/PA15 from JTAG/SWD ownership first (reset default holds them).
   USART pins are configured by uart1_init(). Idempotent. */
void board_init_io(void);

#endif /* BOARD_INIT_H */