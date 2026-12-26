/*
 * tlv320dac3100.h — TI TLV320DAC3100 audio DAC (headphones and a class-D speaker), MCU-independent.
 * https://github.com/BatteryJuice4/tlv320dac3100-driver — MIT licence.
 *
 * Written from TI's datasheet SLAS671C (January 2017). The chip takes 16-bit stereo I2S from
 * your MCU and drives a pair of headphones and a small mono speaker; it is set up over I2C.
 * This driver:
 *   - works out the clocks from the I2S bit clock alone (no MCLK): the PLL runs from BCLK
 *     (page 0 / register 4 = 01b in D3-D2, Table 6-35), and dac3100_clocks() finds P, R, J,
 *     NDAC, MDAC and DOSR within the limits of §6.3.11.1 and §6.3.10.1;
 *   - powers the path to the headphones or the speaker, in the order §6.3.10.14 gives, and
 *     back down again (the PLL last);
 *   - sets the volume in the DAC's 0.5 dB steps (registers 65 and 66);
 *   - watches the headphone jack (headset detection, register 67) and puts insertions and
 *     removals on the chip's GPIO1 pin as INT1 (registers 48 and 51).
 * The same driver runs the TLV320DAC3101 (SLAS666B, October 2018): its register map is the same
 * with a second class-D speaker driver (SPR); call dac3100_set_chip() after dac3100_init().
 * No allocation, no platform headers. You provide I2C and a wait (dac3100_bus_t).
 *
 * The jack's debounce timer runs from the chip's internal oscillator: page 3 / register 16
 * resets to "MCLK" (Table 6-118), which never ticks without an MCLK.
 *
 * UNTESTED ON HARDWARE: checked against the datasheet with a host unit test only.
 */
#ifndef TLV320DAC3100_H
#define TLV320DAC3100_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DAC3100_ADDR 0x18 /* 7-bit, fixed (§6.1: 001 1000) */

typedef struct {
    void *ctx;
    /* Writes tx, then if nrx > 0 reads rx after a repeated start. 0, or negative: no answer. */
    int (*i2c)(void *ctx, uint8_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx);
    /* Waits at least ms milliseconds. */
    void (*wait_ms)(void *ctx, unsigned ms);
} dac3100_bus_t;

typedef enum {
    DAC3100_CHIP_3100 = 0, /* TLV320DAC3100: one (mono) class-D speaker driver */
    DAC3100_CHIP_3101 = 1, /* TLV320DAC3101: two, left (SPL) and right (SPR) */
} dac3100_chip_t;

typedef struct {
    dac3100_bus_t bus;
    uint8_t addr;
    int page; /* the page selected, -1: unknown */
    dac3100_chip_t chip;
} dac3100_t;

/* The clock dividers (§6.3.11). PLL_CLK = PLL_CLKIN x R x J / P (D = 0) =
 * NDAC x MDAC x DOSR x fS. */
typedef struct {
    uint8_t p, r, j;
    uint8_t ndac, mdac;
    uint16_t dosr;
    uint32_t pll_hz;
} dac3100_clocks_t;

typedef enum {
    DAC3100_SPEAKER = 1,
    DAC3100_HEADPHONES = 2,
} dac3100_out_t;

typedef enum {
    DAC3100_OK = 0,
    DAC3100_E_BUS = -1,   /* no answer on I2C */
    DAC3100_E_CLOCK = -2, /* no dividers fit this bit clock and rate */
    DAC3100_E_ARG = -3,
} dac3100_err_t;

/* Works out the dividers for a PLL fed with pll_in_hz (the bit clock) and sample rate fs.
 * Filter A (up to 48 kHz) and processing block PRB_P1: DOSR a multiple of 8 with 2.8 MHz <
 * DOSR x fS < 6.2 MHz, MDAC x DOSR / 32 >= 8. False if nothing fits. Pure. */
bool dac3100_clocks(uint32_t pll_in_hz, uint32_t fs, dac3100_clocks_t *out);

/* Checks that the chip answers and resets it (software reset, then 1 ms, §6.3.3). Call after
 * its supplies are up and its RESET pin is high. */
int dac3100_init(dac3100_t *d, const dac3100_bus_t *bus);

/* Which chip is fitted (dac3100_init() assumes the DAC3100). With the DAC3101, the speaker
 * output drives both speakers in stereo: page 1 / registers 32 (D6: SPR on), 39 (right volume
 * to SPR) and 43 (SPR gain and mute) as well as 32 D7, 38 and 42 (SLAS666B Tables 6-99 to
 * 6-110). Nothing is written until dac3100_start(). */
int dac3100_set_chip(dac3100_t *d, dac3100_chip_t chip);

/* Sets the clocks for I2S 16-bit stereo at fs, the chip a slave, the PLL fed by BCLK =
 * bclk_per_frame x fs (32 for 16-bit stereo), and powers the PLL and dividers (about 10 ms
 * before the PLL's clock is there, §6.3.11.1; this waits for it). */
int dac3100_clock(dac3100_t *d, uint32_t fs, unsigned bclk_per_frame);

/* Powers the path to one output and the DACs, then unmutes. The I2S clocks must be running. */
int dac3100_start(dac3100_t *d, dac3100_out_t out);

/* 0..100: 0 mutes; 1..100 are -50 dB to 0 dB, even steps in dB. */
int dac3100_volume(dac3100_t *d, int percent);

/* Mutes, powers the drivers and DACs down, then the dividers and the PLL. */
int dac3100_stop(dac3100_t *d);

/* Headset detection on or off, with insertions and removals as a 2 ms high pulse on GPIO1. */
int dac3100_jack_watch(dac3100_t *d, bool on);

/* Whether headphones are in the jack now (register 46 D4); reads and so clears the sticky
 * flags (register 44) that let GPIO1 pulse again. */
int dac3100_jack(dac3100_t *d, bool *in);

/* For dac3100_volume(): the register value for percent (two's complement 0.5 dB steps). Pure. */
uint8_t dac3100_volume_code(int percent);

#ifdef __cplusplus
}
#endif

#endif
