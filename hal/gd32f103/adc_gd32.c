/*
  adc_gd32.c — ADC0 channel-8 (PB0) polled key reader. See adc_gd32.h.
  Part of open-genmitsu. GPLv3.

  All register offsets / bit fields / sequences are cited to the GD32F10x UM
  Rev3.0 (owner-provided public chip doc, kept out of git per .gitignore *.pdf):
    §11.7   register map (STAT 0x00, CTL0 0x04, CTL1 0x08, SAMPT1 0x10, RSQ0
            0x2C, RSQ2 0x34, RDATA 0x4C; ADC0 base 0x40012400).
    §11.4.1 foreground calibration (ADCON=1 -> 14 CK_ADC -> RSTCLB -> CLB -> wait).
    §11.4.3 ADC enable (ADCON) + stabilization (tsu).
    §11.4.5 single-conversion mode (RSQ channel + sample time + SWRCST trigger,
            wait EOC, one-CK_ADC delay, read RDATA).
    §5.3.2  ADC clock prescaler ADCPSC in RCU_CFG0 (= RCC_CFGR): bits 15:14 + 28.
            Reset /2 = 36 MHz EXCEEDS the 14 MHz ADC max, so we program /8 = 9 MHz.
  Datasheet (GD32F103xx): PB0 = ADC01_IN8. Sample time for the (high-impedance)
  divider is set to the maximum 239.5 cycles for accuracy; speed is irrelevant
  for a polled key scan.
*/
#include "gd32f103.h"
#include "gpio_gd32f103.h"
#include "board_config.h"
#include "adc_gd32.h"

void delay_ms(uint16_t ms);   /* weak, system_gd32f103.c; uint16_t = grbl nuts_bolts.h (LTO ODR match) */

#define KEY_PORT  ((gpio_port_t)BOARD_KEY_ADC_PORT)
#define KEY_PIN   BOARD_KEY_ADC_PIN
#define KEY_CH    BOARD_KEY_ADC_CHANNEL

/* Channel `ch` (0..9) sample-time field lives in SAMPT1 at bits (3*ch+2 : 3*ch).
   Encoding 111 = 239.5 cycles (UM §11.7.5). Channel 8 -> bits 26:24. */
#define ADC_SAMPT1_SPT(ch)  (0x7UL << (3u * (ch)))
#define ADC_SAMPT1_MASK(ch) (0x7UL << (3u * (ch)))

void adc_gd32_key_init(void)
{
  /* Key pin -> analog input (disconnects the digital Schmitt trigger; UM GPIO
     Table 7-1: CTL=00, MD=00). */
  gpio_clock_enable(KEY_PORT);
  gpio_configure(KEY_PORT, KEY_PIN, GPIO_MODE_ANALOG);

  /* ADC0 peripheral clock + prescaler. CK_ADC = CK_APB2/8 = 9 MHz (<= 14 MHz
     max). ADCPSC[1:0]=RCC_CFGR bits15:14, ADCPSC[2]=bit28 (/8 = 011). */
  RCC_APB2ENR |= RCC_APB2ENR_ADC0EN;
  RCC_CFGR = (RCC_CFGR & ~RCC_CFGR_ADCPSC_MASK) | RCC_CFGR_ADCPSC_DIV8;

  /* Wake the ADC (ADCON=1) + stabilization (UM §11.4.3 tsu / §11.4.1 14 CK_ADC;
     1 ms is far more than enough at 9 MHz). */
  ADC0_CTL1 = ADC_CTL1_ADCON;
  delay_ms(1);

  /* Foreground calibration (UM §11.4.1): reset the cal registers, start CLB,
     wait for hardware to clear it. CAVEAT: UM §11.4.1 notes that MEDIUM-DENSITY
     devices (16..128 KB flash — this GD32F103CBT6) do NOT implement the
     foreground-calibration function, so the CLB/RSTCLB handshake may never
     complete on this part. The waits are therefore BOUNDED: if a bit does not
     clear we stop waiting and continue (calibration refines accuracy, it is not
     required for a conversion to happen). An unbounded wait on a bit that never
     clears would hang the whole firmware before the first key read. */
  ADC0_CTL1 = ADC_CTL1_ADCON | ADC_CTL1_RSTCLB;
  for (uint32_t g = 0; g < 100000u && (ADC0_CTL1 & ADC_CTL1_RSTCLB); g++) { }
  ADC0_CTL1 = ADC_CTL1_ADCON | ADC_CTL1_CLB;
  for (uint32_t g = 0; g < 100000u && (ADC0_CTL1 & ADC_CTL1_CLB); g++) { }

  /* Single-conversion setup (UM §11.4.5):
     - routine sequence length 1 (RSQ0.RL = 0), first channel = KEY_CH (RSQ2.RSQ0).
     - max sample time for the key channel (high-Z divider).
     - LSB/right alignment (DAL=0), software trigger (ETSRC=111), single (CTN=0). */
  ADC0_RSQ0 = 0UL;                                   /* RL=0 -> 1 conversion */
  ADC0_RSQ2 = (uint32_t)KEY_CH & 0x1FUL;             /* RSQ0[4:0] = channel  */
  ADC0_SAMPT1 = (ADC0_SAMPT1 & ~ADC_SAMPT1_MASK(KEY_CH))
              |  ADC_SAMPT1_SPT(KEY_CH);             /* 239.5 cycles         */
  ADC0_CTL1 = ADC_CTL1_ADCON | ADC_CTL1_ETSRC_SW;    /* single + SW trigger  */
}

uint32_t adc_gd32_read_ch(uint8_t ch)
{
  if (ch > 9u) {
    return 0xFFFFFFFFu;   /* no such channel on this part (PC0-5 phantom on LQFP48) */
  }

  /* Reprogram the routine for this channel: RSQ0 slot 0 = `ch`, max sample
     time for `ch` (high-impedance sources). Safe between conversions (the
     caller always reads after a completed one, so no conversion is in
     flight when RSQ2/SAMPT1 are rewritten). */
  ADC0_RSQ2 = (uint32_t)ch & 0x1FUL;             /* RSQ0[4:0] = channel    */
  ADC0_SAMPT1 = (ADC0_SAMPT1 & ~ADC_SAMPT1_MASK(ch))
              |  ADC_SAMPT1_SPT(ch);             /* 239.5 cycles           */

  /* Start one routine conversion (SWRCST; ETSRC=111 selects it as the source). */
  ADC0_CTL1 |= ADC_CTL1_SWRCST;

  /* Wait for end-of-conversion (polled; no EOC interrupt). BOUNDED: one routine
     conversion needs ~252 CK_ADC (~28 us at the 9 MHz ADC clock), so this guard
     is a generous few-ms cap. If EOC never sets (ADC not converting / not
     clocked / misconfigured) we stop waiting instead of hanging and return
     whatever RDATA holds, so the caller (and the heartbeat) keep running. */
  uint32_t guard = 0;
  while ((ADC0_STAT & ADC_STAT_EOC) == 0) {
    if (++guard >= 100000u) { break; }
  }

  /* UM §11.4.5: after EOC, wait one CK_ADC before reading RDATA. A short
     volatile loop covers it (reading RDATA below also clears EOC). */
  for (volatile int i = 0; i < 8; i++) { }

  return ADC0_RDATA & 0xFFFUL;   /* 12-bit, LSB-aligned (DAL=0) */
}

uint32_t adc_gd32_key_read(void)
{
  return adc_gd32_read_ch(KEY_CH);
}