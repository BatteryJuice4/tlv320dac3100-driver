# tlv320dac3100-driver

A small, MCU-independent C driver for TI's **TLV320DAC3100**: a stereo audio DAC with a
**headphone driver**, a **mono class-D speaker amplifier** and **headphone-jack detection**,
set up over I2C and fed 16-bit I2S. Written from TI's datasheet SLAS671C (January 2017).

- **No MCLK needed.** The PLL runs from the I2S bit clock; `dac3100_clocks()` finds the
  dividers (P, R, J, NDAC, MDAC, DOSR) within the datasheet's limits for any common rate.
- **Power-up and power-down in the datasheet's order**: clocks, output drivers, DACs, then
  unmute; mute, drivers and DACs off, the PLL last.
- **Headphones or speaker**, volume in 0.5 dB steps (0..100 %, 0 mutes).
- **Also the TLV320DAC3101** (SLAS666B), the same chip with **stereo** class-D speaker
  amplifiers: call `dac3100_set_chip(&d, DAC3100_CHIP_3101)` after `dac3100_init()` and the
  speaker output drives both speakers.
- **Jack detection** with insertions and removals as a pulse on GPIO1 (INT1); the debounce
  timer runs from the chip's own oscillator, so it works without an MCLK.
- No platform code and no allocation: you give it an I2C call and a wait
  (`dac3100_bus_t`), and send the samples over I2S yourself.
- C11, MIT licence.

## Status

**Untested on hardware.** Checked against the datasheet with a host unit test
(`test/test_tlv320dac3100.c`, a fake chip). The class-D gain (12 dB) is a starting value to
tune with your speaker.

## Use

```c
#include "tlv320dac3100.h"

static int my_i2c(void *ctx, uint8_t addr, const uint8_t *tx, size_t ntx,
                  uint8_t *rx, size_t nrx);          /* your MCU's I2C */
static void my_wait(void *ctx, unsigned ms);         /* your sleep */

dac3100_t dac;
dac3100_bus_t bus = {NULL, my_i2c, my_wait};

/* supplies up, RESET high, then: */
dac3100_init(&dac, &bus);
dac3100_jack_watch(&dac, true);        /* GPIO1 pulses when headphones go in or out */

/* start your I2S (BCLK = 32 x fs for 16-bit stereo), then: */
dac3100_clock(&dac, 48000, 32);
bool in;
dac3100_jack(&dac, &in);
dac3100_start(&dac, in ? DAC3100_HEADPHONES : DAC3100_SPEAKER);
dac3100_volume(&dac, 70);
/* ... play ... */
dac3100_stop(&dac);                    /* then stop I2S */
```

Supplies (§7.3 of the datasheet): AVDD and HPVDD 2.7–3.6 V, DVDD 1.65–1.95 V, IOVDD
1.1–3.6 V, SPKVDD 2.7–5.5 V and never below AVDD. Headset detection needs AVDD.

## Build and test

```bash
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

Made for [Almanac](https://github.com/BatteryJuice4/Almanac), a handheld organiser.
