/*
  mpgtest_main.c — MPG pendant pin-spike bench image (GD32F103 3018-ProVer-V2).

  PURPOSE (2026-12-12, MPG discovery — owner pendant facts):
    The pendant is a passive DB-15 device: a quadrature encoder (A/B/GND/VCC)
    + two rotary selector dials that MAKE CONTACTS on the connector (~11
    contacts; 4 + 11 = 15 = the DB-15 pin count). No battery, no MCU. Stock
    firmware moves the machine with it (owner-verified) => true A/B quadrature
    on PA0/PA1 (dirty-agent Q23: EXTI1/PA1 both-edges -> FUN_0800B91C).
    OPEN: how do the dial contacts reach the MCU? Two hypotheses:
      H1 (digital one-hot): the dial lines are the six "mystery" digital masks
         the stock jog scanner FUN_080121D6 reads — PC13/PC14/PC15 (axis
         0x2000/0x4000/0x8000 -> 'X'/'Y'/'Z') + PB4/PB5/PA12 (feed 0x10/0x20/
         0x1000) — spec 04 §2, DIRTY_AGENT_QUESTIONS Q24. The panel keys are
         fully covered by the PB0 analog ladder (spec 18), so nothing else on
         this board plausibly owns those six pins.
      H2 (shared analog ladder): the dials ride the PB0 key ladder (ADC0 IN8).
    This image observes BOTH at once: a digital scan of the six candidates +
    PA0/PA1, and an ADC scan of every ADC-capable pin not needed elsewhere
    (ch2..ch9 = PA2..PA7 step/dir, PB0 key ladder, PB1). Turn the dials /
    spin the wheel and read the serial log: whichever lines move ARE the
    pendant wiring. Combined with the owner's DB-15 continuity matrix
    (pendant side), that yields the complete map with no PCB tracing.

  SAFETY: NO motion. No grbl, no stepper/enable init (the enable rail PA15 is
  never asserted — driver disabled even if a step pin floated), no serial RX
  consumption. The six candidate pins + PA0/PA1 are CONFIGURED AS INPUTS
  (read-only); PA2..PA7/PB0/PB1 as analog inputs. Nothing here can drive a
  motor. Same bench posture as uitest/paneltest. Drop build/mpgtest/
  firmware.bin on the SD as firmware.bin (stock bootloader chain).

  LOG LEGEND (115200 8N1):
    [boot] baseline levels of every watched pin (pendant unplugged: pull-ups
           read 1; a dial line shorted to GND by the pendant reads 0).
    [dig]  <pin> <old>-><new>   a candidate digital line changed (10 Hz scan)
    [adc]  ch<n> <name> <old>-><new>   an ADC pin moved > 8 counts (10 Hz scan,
           hysteresis-guarded). ch8 PB0 moving with the dials => H2 (shared
           ladder). Clean 0/~4095 steps => that pin is a digital line the
           pendant switches to a rail.
    [mpg]  A=<0/1> B=<0/1> eA=<n> eB=<n>   quadrature lines + observed edge
           counts (1 kHz sampling — slow wheel turns; quadrature itself is
           already stock-proven, this just confirms the PA0/PA1 wiring).
    alive  <n>    1 Hz heartbeat.
    [state pu] PC13=1 PC14=1 PC15=1 PA12=1 PB4=1 PB5=1
           the one-line binary state of the six unmapped GPIOs, printed EVERY
           second (the quick readout; "pu"/"pd" = current pull config).
    Every 10 s a verbose --- state dump --- follows (per-pin lines + ADC).

  SERIAL COMMANDS (send any time over the same 115200 line):
    'u' -> six candidates as pull-up inputs   (boot default)
    'd' -> six candidates as pull-down inputs
    POLARITY PROTOCOL: with 'u', a dial closure to GND flips a line 1->0
    (visible as [dig]). If NO candidate line moves under 'u', send 'd':
    a closure to VCC then flips a line 0->1. (A closed-to-rail line reads
    identically to "open" under the matching pull — hence the two-config
    sweep; the stock fw's own pull config is dirty-agent Q29(b).)

  OWNER PENDANT MODEL (2026-12-12 — generic pendant, to verify):
    16 wires, 4 = pwr/gnd. Encoding hypothesis: axis = 2 bits (00=X, 10=Y,
    01=Z; 11 = the generic 4th axis this 3-axis machine lacks); step = 2 bits
    (00=1x, 10=10x, 01=100x). So FOUR of the six candidates should move as a
    PAIR with each dial — note which pair is axis vs step, and that both-low
    is the default position. The other two candidates stay static (unused by
    this pendant) — or move with something unexpected (report it).

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "gpio_gd32f103.h"
#include "adc_gd32.h"

/* Port-layer primitives (defined in uart_gd32f103.c / system_gd32f103.c). */
void uart1_init(uint32_t baud);
void uart1_send_byte(char c);
void uart1_send_string(const char *s);
void delay_ms(uint32_t ms);
int  uart1_available(void);   /* non-blocking RX check (RXNE latches — no loss) */
int  uart1_getc(void);        /* one RX byte (call only after uart1_available)  */

/* ---- small serial number formatter (bench-log only; same as uitest) ---- */
static void send_u32(uint32_t v)
{
  char buf[11];
  int i = 10;
  buf[10] = '\0';
  do { buf[--i] = (char)('0' + (v % 10)); v /= 10; } while (v);
  uart1_send_string(&buf[i]);
}

/* ---- H1 candidate lines: the six mystery masks of FUN_080121D6 -------------
   spec 04 §2 (vendor masks) + DIRTY_AGENT_QUESTIONS Q24. Bench-spike local
   table (no board_config constants exist — these pins are unmapped on this
   board by design; that is the whole point of the spike). */
typedef struct {
  gpio_port_t port;
  uint32_t    pin;
  const char *name;
  uint32_t    vendor_mask;   /* the mask the stock scanner reads (evidence) */
} mpg_cand_t;

static const mpg_cand_t k_cands[] = {
  { GPIO_PORT_C, 13, "PC13", 0x2000u },  /* axis-select mask -> 'X' */
  { GPIO_PORT_C, 14, "PC14", 0x4000u },  /* axis-select mask -> 'Y' */
  { GPIO_PORT_C, 15, "PC15", 0x8000u },  /* axis-select mask -> 'Z' */
  { GPIO_PORT_B,  4, "PB4",  0x0010u },  /* feed mask (PB4 = NJTRST — SWJ
                                            released below; bench-proven
                                            pattern, ledger A10)          */
  { GPIO_PORT_B,  5, "PB5",  0x0020u },  /* feed mask */
  { GPIO_PORT_A, 12, "PA12", 0x1000u },  /* feed mask */
};
#define CAND_COUNT ((int)(sizeof(k_cands) / sizeof(k_cands[0])))

/* ---- ADC channels scanned: 2..9 (GD32F103xx datasheet pin map) -------------
   ch0/ch1 = PA0/PA1 stay DIGITAL (the quadrature monitor). PA2..PA7 are the
   step/dir pins in production — here they are plain analog inputs (floating;
   the scan also opportunistically shows the opto-network idle levels). */
static const char *const k_adc_names[] = {
  /* 0 */ "PA0", /* 1 */ "PA1", /* 2 */ "PA2", /* 3 */ "PA3", /* 4 */ "PA4",
  /* 5 */ "PA5", /* 6 */ "PA6", /* 7 */ "PA7", /* 8 */ "PB0", /* 9 */ "PB1",
};
#define ADC_CH_FIRST   2u
#define ADC_CH_LAST    9u
#define ADC_HYSTERESIS 8u   /* 12-bit counts; ladder taps are hundreds apart */

static uint8_t  s_dig_last[CAND_COUNT];
static uint16_t s_adc_last[ADC_CH_LAST + 1u];
static bool     s_adc_valid[ADC_CH_LAST + 1u];

/* Quadrature monitor state (PA0 = A, PA1 = B — dirty-agent Q23). */
static uint8_t  s_ab_last;          /* bit0 = A, bit1 = B */
static uint32_t s_edges_a;
static uint32_t s_edges_b;

static void log_dig_line(const mpg_cand_t *c, uint8_t oldv, uint8_t newv)
{
  uart1_send_string("[dig] ");
  uart1_send_string(c->name);
  uart1_send_string(" ");
  uart1_send_byte((char)('0' + oldv));
  uart1_send_string("->");
  uart1_send_byte((char)('0' + newv));
  uart1_send_string("\r\n");
}

static void log_adc_line(uint8_t ch, uint16_t oldv, uint16_t newv)
{
  uart1_send_string("[adc] ch");
  uart1_send_byte((char)('0' + ch));
  uart1_send_string(" ");
  uart1_send_string(k_adc_names[ch]);
  uart1_send_string(" ");
  send_u32(oldv);
  uart1_send_string("->");
  send_u32(newv);
  uart1_send_string("\r\n");
}

static void scan_digital(void)
{
  for (int i = 0; i < CAND_COUNT; i++) {
    uint8_t v = gpio_read(k_cands[i].port, k_cands[i].pin) ? 1u : 0u;
    if (v != s_dig_last[i]) {
      log_dig_line(&k_cands[i], s_dig_last[i], v);
      s_dig_last[i] = v;
    }
  }
}

/* Pull-mode state for the six candidates ('u'/'d' serial commands — the
   polarity sweep: GND closures read 0 under pull-ups, VCC closures read 1
   under pull-downs). Reconfiguring flips the idle levels, so the next scan
   logs the transitions — that IS the evidence, don't resync s_dig_last. */
static bool s_pull_up = true;

static void set_candidate_pulls(bool pull_up)
{
  s_pull_up = pull_up;
  for (int i = 0; i < CAND_COUNT; i++) {
    gpio_configure(k_cands[i].port, k_cands[i].pin,
                   pull_up ? GPIO_MODE_INPUT_PU : GPIO_MODE_INPUT_PD);
  }
}

/* One-line binary state of the six unmapped GPIOs — the quick readout
   (1 Hz cadence, alongside the heartbeat). */
static void log_state_line(void)
{
  uart1_send_string("[state ");
  uart1_send_string(s_pull_up ? "pu" : "pd");
  uart1_send_string("]");
  for (int i = 0; i < CAND_COUNT; i++) {
    uart1_send_string(" ");
    uart1_send_string(k_cands[i].name);
    uart1_send_string("=");
    uart1_send_byte((char)('0' + (gpio_read(k_cands[i].port, k_cands[i].pin) ? 1u : 0u)));
  }
  uart1_send_string("\r\n");
}

static void scan_adc(void)
{
  for (uint8_t ch = ADC_CH_FIRST; ch <= ADC_CH_LAST; ch++) {
    uint16_t v = (uint16_t)adc_gd32_read_ch(ch);
    if (!s_adc_valid[ch]) {
      /* Baseline: log it once so the boot state is on the record. */
      uart1_send_string("[adc] ch");
      uart1_send_byte((char)('0' + ch));
      uart1_send_string(" ");
      uart1_send_string(k_adc_names[ch]);
      uart1_send_string(" =");
      send_u32(v);
      uart1_send_string("\r\n");
      s_adc_valid[ch] = true;
      s_adc_last[ch]  = v;
      continue;
    }
    uint16_t diff = (v > s_adc_last[ch]) ? (uint16_t)(v - s_adc_last[ch])
                                         : (uint16_t)(s_adc_last[ch] - v);
    if (diff > ADC_HYSTERESIS) {
      log_adc_line(ch, s_adc_last[ch], v);
      s_adc_last[ch] = v;
    }
  }
}

static void log_mpg_state(void)
{
  uart1_send_string("[mpg] A=");
  uart1_send_byte((char)('0' + (s_ab_last & 1u)));
  uart1_send_string(" B=");
  uart1_send_byte((char)('0' + ((s_ab_last >> 1) & 1u)));
  uart1_send_string(" eA=");
  send_u32(s_edges_a);
  uart1_send_string(" eB=");
  send_u32(s_edges_b);
  uart1_send_string("\r\n");
}

/* 1 kHz quadrature sampling: count edges on each line independently. A slow
   wheel turn is all this needs (the encoder itself is stock-proven); fast
   turns under-count, which is fine for a wiring spike. */
static void sample_mpg(void)
{
  uint8_t ab = (uint8_t)((gpio_read(GPIO_PORT_A, 0) ? 1u : 0u) |   /* A = PA0 */
                         (gpio_read(GPIO_PORT_A, 1) ? 2u : 0u));   /* B = PA1 */
  if (ab != s_ab_last) {
    if ((ab ^ s_ab_last) & 1u) { s_edges_a++; }
    if ((ab ^ s_ab_last) & 2u) { s_edges_b++; }
    s_ab_last = ab;
  }
}

/* Full state dump (10 s cadence): forces a line per watched pin. */
static void full_dump(void)
{
  uart1_send_string("--- state dump ---\r\n");
  for (int i = 0; i < CAND_COUNT; i++) {
    uart1_send_string("[state] ");
    uart1_send_string(k_cands[i].name);
    uart1_send_string("=");
    uart1_send_byte((char)('0' + (gpio_read(k_cands[i].port, k_cands[i].pin) ? 1u : 0u)));
    uart1_send_string("\r\n");
  }
  for (uint8_t ch = ADC_CH_FIRST; ch <= ADC_CH_LAST; ch++) {
    uart1_send_string("[state] ch");
    uart1_send_byte((char)('0' + ch));
    uart1_send_string(" ");
    uart1_send_string(k_adc_names[ch]);
    uart1_send_string("=");
    send_u32(adc_gd32_read_ch(ch));
    uart1_send_string("\r\n");
  }
  log_mpg_state();
}

int main(void)
{
  uart1_init(115200);
  uart1_send_string("\r\n=== open-genmitsu MPG pendant pin spike ===\r\n");
  uart1_send_string("passive DB-15 pendant: H1 = digital lines PC13/14/15 + PB4/PB5/PA12,\r\n");
  uart1_send_string("H2 = shared PB0 ladder (ADC ch8). Watch [dig]/[adc] while turning dials.\r\n");
  uart1_send_string("NO motion: inputs/analog only; no grbl, no stepper/enable init.\r\n");

  /* Free PA15/PB3/PB4 (JTAG) so PB4 is readable — bench-proven GD32 encodings
     (ledger A10, SWJ_CFG=010; the same call board_init_io() makes). */
  uint32_t rel = gpio_release_debug_pins();
  uart1_send_string("[boot] SWJ release mask=0x");
  {
    static const char hx[] = "0123456789ABCDEF";
    for (int s = 28; s >= 0; s -= 4) { uart1_send_byte(hx[(rel >> s) & 0xFu]); }
  }
  uart1_send_string("\r\n");

  /* Port clocks for everything we touch. */
  gpio_clock_enable(GPIO_PORT_A);
  gpio_clock_enable(GPIO_PORT_B);
  gpio_clock_enable(GPIO_PORT_C);

  /* H1 candidates + quadrature lines: pull-up inputs (read-only). A pendant
     contact closing a line to GND reads 0; to VCC reads 1; open reads 1 (PU). */
  for (int i = 0; i < CAND_COUNT; i++) {
    gpio_configure(k_cands[i].port, k_cands[i].pin, GPIO_MODE_INPUT_PU);
    s_dig_last[i] = gpio_read(k_cands[i].port, k_cands[i].pin) ? 1u : 0u;
  }
  gpio_configure(GPIO_PORT_A, 0, GPIO_MODE_INPUT_PU);   /* MPG A */
  gpio_configure(GPIO_PORT_A, 1, GPIO_MODE_INPUT_PU);   /* MPG B */
  s_ab_last = (uint8_t)((gpio_read(GPIO_PORT_A, 0) ? 1u : 0u) |
                        (gpio_read(GPIO_PORT_A, 1) ? 2u : 0u));

  /* H2 analog side: PB0 (key ladder, ch8) + the free ADC-capable pins. */
  adc_gd32_key_init();                     /* ADC0 up + PB0 analog (ch8) */
  gpio_configure(GPIO_PORT_A, 2, GPIO_MODE_ANALOG);   /* ch2 .. ch7 */
  gpio_configure(GPIO_PORT_A, 3, GPIO_MODE_ANALOG);
  gpio_configure(GPIO_PORT_A, 4, GPIO_MODE_ANALOG);
  gpio_configure(GPIO_PORT_A, 5, GPIO_MODE_ANALOG);
  gpio_configure(GPIO_PORT_A, 6, GPIO_MODE_ANALOG);
  gpio_configure(GPIO_PORT_A, 7, GPIO_MODE_ANALOG);
  gpio_configure(GPIO_PORT_B, 1, GPIO_MODE_ANALOG);   /* ch9 (PB1) */

  uart1_send_string("[boot] watching: dig=");
  for (int i = 0; i < CAND_COUNT; i++) {
    uart1_send_string(k_cands[i].name);
    uart1_send_string(i < CAND_COUNT - 1 ? "," : "");
  }
  uart1_send_string(" + PA0/PA1 (mpg); adc=ch2..ch9\r\n");
  uart1_send_string("[boot] baseline:\r\n");
  for (int i = 0; i < CAND_COUNT; i++) {
    uart1_send_string("[dig] ");
    uart1_send_string(k_cands[i].name);
    uart1_send_string(" =");
    uart1_send_byte((char)('0' + s_dig_last[i]));
    uart1_send_string("\r\n");
  }
  uart1_send_string("[mpg] A=");
  uart1_send_byte((char)('0' + (s_ab_last & 1u)));
  uart1_send_string(" B=");
  uart1_send_byte((char)('0' + ((s_ab_last >> 1) & 1u)));
  uart1_send_string(" (idle)\r\n");
  scan_adc();   /* logs the ch2..ch9 baselines once */

  uint32_t beat = 0;   /* 1 Hz heartbeat counter */
  uint32_t sub  = 0;   /* 10 Hz sub-counter      */
  uint32_t tick = 0;   /* 1 ms tick              */
  for (;;) {
    /* 1 kHz: quadrature sampling (never blocks: two GPIO reads). */
    sample_mpg();

    /* Serial commands ('u'/'d' pull sweep). RXNE latches until read, so even
       a slow poll never loses a byte. */
    while (uart1_available()) {
      int c = uart1_getc();
      if (c == 'u' || c == 'U') {
        set_candidate_pulls(true);
        uart1_send_string("[cmd] pull-UPS on (default) — GND closures read 0\r\n");
      } else if (c == 'd' || c == 'D') {
        set_candidate_pulls(false);
        uart1_send_string("[cmd] pull-DOWNS on — VCC closures read 1\r\n");
      }
    }

    delay_ms(1);

    if (++tick >= 100u) {           /* 10 Hz: candidate + ADC scans */
      tick = 0;
      scan_digital();
      scan_adc();
      log_mpg_state();

      if (++sub >= 10u) {           /* 1 Hz: heartbeat + one-line state */
        sub = 0;
        uart1_send_string("alive ");
        send_u32(beat++);
        uart1_send_string("\r\n");
        log_state_line();
        if ((beat % 10u) == 1u) { full_dump(); }
      }
    }
  }
  return 0;   /* not reached */
}