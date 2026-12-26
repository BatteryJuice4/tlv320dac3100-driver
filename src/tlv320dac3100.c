/*
 * tlv320dac3100.c — see tlv320dac3100.h. Register numbers and values from SLAS671C, §6.4.
 */
#include "tlv320dac3100.h"

#include <string.h>

/* Page 0 */
#define P0_SW_RESET  1   /* D0: reset (self-clearing) */
#define P0_CLK_MUX   4   /* D3-D2 PLL_CLKIN, D1-D0 CODEC_CLKIN (Table 6-35) */
#define P0_PLL_PR    5   /* D7 power, D6-D4 P (0 = 8), D3-D0 R (0 = 16) */
#define P0_PLL_J     6
#define P0_PLL_D_MSB 7   /* written before LSB, LSB right after (Table 6-38) */
#define P0_PLL_D_LSB 8
#define P0_NDAC      11  /* D7 power, D6-D0 value (0 = 128) */
#define P0_MDAC      12
#define P0_DOSR_MSB  13
#define P0_DOSR_LSB  14
#define P0_IFACE1    27  /* D7-D6 00 I2S, D5-D4 00 16 bits, D3 BCLK out, D2 WCLK out */
#define P0_FLAGS_STICKY 44 /* D4 insertion or removal (cleared when read) */
#define P0_FLAGS     46  /* D4 1: inserted */
#define P0_INT1      48  /* D7 headset insertion, D0 0: one pulse */
#define P0_GPIO1     51  /* D5-D2 0101: INT1 out */
#define P0_PRB       60  /* D4-D0 the processing block */
#define P0_DAC_PATH  63  /* D7/D6 power, D5-D4/D3-D2 paths, D1-D0 soft step */
#define P0_DAC_MUTE  64  /* D3 left, D2 right muted */
#define P0_DAC_VOL_L 65
#define P0_DAC_VOL_R 66
#define P0_HEADSET   67  /* D7 enable, D6-D5 what (read), D4-D2 debounce */
#define P0_VOL_PIN   116 /* D7 0: volume by register */
/* Page 1 */
#define P1_HP_DRV    31  /* D7/D6 HPL/HPR power, D4-D3 common mode, D2 write 1 */
#define P1_SPK_AMP   32  /* D7 power, D6-D1 reset value 000011 */
#define P1_HP_POP    33  /* D6-D3 power-on time, D2-D1 ramp step */
#define P1_MIX       35  /* D7-D6 DAC_L route, D3-D2 DAC_R route */
#define P1_VOL_HPL   36  /* D7 route on, D6-D0 attenuation (0 = 0 dB) */
#define P1_VOL_HPR   37
#define P1_VOL_SPK   38
#define P1_HPL       40  /* D6-D3 PGA, D2 1: not muted, D1 write 1, D0 gains applied */
#define P1_HPR       41
#define P1_SPK       42  /* D4-D3 gain, D2 1: not muted, D0 gains applied */
#define P1_VOL_SPR   39  /* DAC3101 only: right volume to SPR (SLAS666B Table 6-106) */
#define P1_SPR       43  /* DAC3101 only: SPR, as register 42 (Table 6-110) */
/* Page 3 */
#define P3_TIMER_CLK 16  /* D7 0: internal oscillator, D6-D0 divider (Table 6-118) */

#define PLL_MIN_HZ 80000000u
#define PLL_MAX_HZ 110000000u
#define PRB_P1_RC  8 /* PRB_P1's resource class (Table 6-12 / §6.3.10.1) */

static int write_regs(dac3100_t *d, uint8_t reg, const uint8_t *v, size_t n)
{
    uint8_t b[8];
    if (n > sizeof(b) - 1) {
        return DAC3100_E_ARG;
    }
    b[0] = reg;
    memcpy(b + 1, v, n);
    return d->bus.i2c(d->bus.ctx, d->addr, b, n + 1, NULL, 0) < 0 ? DAC3100_E_BUS : DAC3100_OK;
}

static int page(dac3100_t *d, int p)
{
    if (d->page == p) {
        return DAC3100_OK;
    }
    uint8_t v = (uint8_t)p;
    int rc = write_regs(d, 0, &v, 1);
    d->page = rc == DAC3100_OK ? p : -1;
    return rc;
}

static int wr(dac3100_t *d, int p, uint8_t reg, uint8_t v)
{
    int rc = page(d, p);
    return rc ? rc : write_regs(d, reg, &v, 1);
}

static int rd(dac3100_t *d, int p, uint8_t reg, uint8_t *v)
{
    int rc = page(d, p);
    if (rc) {
        return rc;
    }
    return d->bus.i2c(d->bus.ctx, d->addr, &reg, 1, v, 1) < 0 ? DAC3100_E_BUS : DAC3100_OK;
}

/* Runs a list of {page, reg, value}; stops at the first error. */
typedef struct {
    uint8_t page, reg, value;
} step_t;

static int run(dac3100_t *d, const step_t *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int rc = wr(d, s[i].page, s[i].reg, s[i].value);
        if (rc) {
            return rc;
        }
    }
    return DAC3100_OK;
}

/* ---- Clocks ------------------------------------------------------------------------------ */

bool dac3100_clocks(uint32_t pll_in, uint32_t fs, dac3100_clocks_t *out)
{
    if (!pll_in || !fs || !out) {
        return false;
    }
    /* The largest DOSR first (the best filtering), then the smallest NDAC x MDAC. */
    for (uint32_t dosr = 1016; dosr >= 8; dosr -= 8) {
        uint64_t mod = (uint64_t)dosr * fs;
        if (mod <= 2800000u || mod >= 6200000u) {
            continue;
        }
        for (uint32_t mdac = 1; mdac <= 128; mdac++) {
            if (mdac * dosr / 32 < PRB_P1_RC) {
                continue;
            }
            for (uint32_t ndac = 1; ndac <= 128; ndac++) {
                uint64_t want = (uint64_t)ndac * mdac * dosr * fs; /* CODEC_CLKIN */
                if (want < PLL_MIN_HZ || want > PLL_MAX_HZ) {
                    continue;
                }
                for (uint32_t p = 1; p <= 8; p++) {
                    uint32_t in = pll_in / p;
                    if (pll_in % p || in < 512000u || in > 20000000u) {
                        continue;
                    }
                    /* R x J = want x P / pll_in, a whole number from 4 to 259 */
                    uint64_t rj_num = want * p;
                    if (rj_num % pll_in) {
                        continue;
                    }
                    uint32_t rj = (uint32_t)(rj_num / pll_in);
                    if (rj < 4 || rj > 259) {
                        continue;
                    }
                    for (uint32_t r = 1; r <= 16; r++) {
                        if (rj % r == 0 && rj / r >= 1 && rj / r <= 63) {
                            out->p = (uint8_t)p;
                            out->r = (uint8_t)r;
                            out->j = (uint8_t)(rj / r);
                            out->ndac = (uint8_t)ndac;
                            out->mdac = (uint8_t)mdac;
                            out->dosr = (uint16_t)dosr;
                            out->pll_hz = (uint32_t)want;
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

/* ---- Start and stop --------------------------------------------------------------------- */

int dac3100_init(dac3100_t *d, const dac3100_bus_t *bus)
{
    if (!d || !bus || !bus->i2c || !bus->wait_ms) {
        return DAC3100_E_ARG;
    }
    d->bus = *bus;
    d->addr = DAC3100_ADDR;
    d->page = -1;
    d->chip = DAC3100_CHIP_3100;
    uint8_t v;
    int rc = rd(d, 0, P0_SW_RESET, &v); /* does it answer? */
    if (rc) {
        return rc;
    }
    rc = wr(d, 0, P0_SW_RESET, 0x01);
    d->page = 0; /* a reset selects page 0 */
    if (rc) {
        return rc;
    }
    d->bus.wait_ms(d->bus.ctx, 2); /* memories initialised within 1 ms (§6.3.3) */
    return wr(d, 3, P3_TIMER_CLK, 0x01); /* the internal oscillator, for the jack's timer */
}

int dac3100_clock(dac3100_t *d, uint32_t fs, unsigned bclk_per_frame)
{
    dac3100_clocks_t c;
    if (!dac3100_clocks(fs * bclk_per_frame, fs, &c)) {
        return DAC3100_E_CLOCK;
    }
    const step_t s[] = {
        {0, P0_CLK_MUX, 0x07}, /* PLL_CLKIN = BCLK (01), CODEC_CLKIN = PLL_CLK (11) */
        {0, P0_PLL_J, c.j},
        {0, P0_PLL_D_MSB, 0x00},
        {0, P0_PLL_D_LSB, 0x00},
        {0, P0_PLL_PR, (uint8_t)(0x80 | (c.p & 7) << 4 | (c.r & 15))}, /* power up */
    };
    int rc = run(d, s, sizeof(s) / sizeof(s[0]));
    if (rc) {
        return rc;
    }
    d->bus.wait_ms(d->bus.ctx, 10); /* PLL_CLK about 10 ms after power-up (§6.3.11.1) */
    const step_t t[] = {
        {0, P0_NDAC, (uint8_t)(0x80 | (c.ndac & 0x7F))},
        {0, P0_MDAC, (uint8_t)(0x80 | (c.mdac & 0x7F))},
        {0, P0_DOSR_MSB, (uint8_t)(c.dosr >> 8 & 3)},
        {0, P0_DOSR_LSB, (uint8_t)c.dosr},
        {0, P0_IFACE1, 0x00}, /* I2S, 16 bits, BCLK and WCLK inputs */
        {0, P0_PRB, 0x01},    /* PRB_P1 */
        {0, P0_VOL_PIN, 0x00},
    };
    return run(d, t, sizeof(t) / sizeof(t[0]));
}

uint8_t dac3100_volume_code(int percent)
{
    if (percent <= 0) {
        return 0x81; /* -63.5 dB; the DAC is muted as well */
    }
    if (percent > 100) {
        percent = 100;
    }
    int half_db = -((100 - percent) * 100 + 49) / 99; /* 100 -> 0, 1 -> -100 (-50 dB) */
    return (uint8_t)(half_db & 0xFF);
}

int dac3100_volume(dac3100_t *d, int percent)
{
    uint8_t v = dac3100_volume_code(percent);
    int rc = wr(d, 0, P0_DAC_VOL_L, v);
    rc = rc ? rc : wr(d, 0, P0_DAC_VOL_R, v);
    return rc ? rc : wr(d, 0, P0_DAC_MUTE, percent <= 0 ? 0x0C : 0x00);
}

/* Waits until the drivers' gains have been applied (D0 of their registers), at most ~300 ms. */
static int settle(dac3100_t *d, uint8_t reg)
{
    for (int i = 0; i < 30; i++) {
        uint8_t v;
        int rc = rd(d, 1, reg, &v);
        if (rc) {
            return rc;
        }
        if (v & 1) {
            break;
        }
        d->bus.wait_ms(d->bus.ctx, 10);
    }
    return DAC3100_OK;
}

int dac3100_set_chip(dac3100_t *d, dac3100_chip_t chip)
{
    if (!d || (chip != DAC3100_CHIP_3100 && chip != DAC3100_CHIP_3101)) {
        return DAC3100_E_ARG;
    }
    d->chip = chip;
    return DAC3100_OK;
}

int dac3100_start(dac3100_t *d, dac3100_out_t out)
{
    static const step_t common[] = {
        {1, P1_HP_DRV, 0x04}, /* common mode 1.35 V, drivers off (D2 written 1) */
        {1, P1_HP_POP, 0x32}, /* power-on 153 ms, ramp step 0.98 ms (Table 6-101) */
        {1, P1_MIX, 0x44},    /* DAC_L, DAC_R to the left and right mixers */
    };
    static const step_t hp[] = {
        {1, P1_HPL, 0x06}, /* 0 dB, not muted */
        {1, P1_HPR, 0x06},
        {1, P1_HP_DRV, 0xC4}, /* HPL and HPR on */
        {1, P1_VOL_HPL, 0x80}, /* the mixers to the drivers at 0 dB */
        {1, P1_VOL_HPR, 0x80},
    };
    static const step_t spk[] = {
        {1, P1_SPK, 0x0C},     /* 12 dB, not muted: to tune with the device's speaker */
        {1, P1_SPK_AMP, 0x86}, /* class-D on */
        {1, P1_VOL_SPK, 0x80},
    };
    static const step_t spk2[] = { /* DAC3101: both drivers (reserved D5-D1 kept at 00011) */
        {1, P1_SPK, 0x0C},
        {1, P1_SPR, 0x0C},
        {1, P1_SPK_AMP, 0xC6}, /* SPL and SPR on */
        {1, P1_VOL_SPK, 0x80},
        {1, P1_VOL_SPR, 0x80},
    };
    if (out != DAC3100_SPEAKER && out != DAC3100_HEADPHONES) {
        return DAC3100_E_ARG;
    }
    int rc = run(d, common, sizeof(common) / sizeof(common[0]));
    if (!rc && out == DAC3100_HEADPHONES) {
        rc = run(d, hp, sizeof(hp) / sizeof(hp[0]));
        rc = rc ? rc : settle(d, P1_HPL);
    } else if (!rc && d->chip == DAC3100_CHIP_3101) {
        rc = run(d, spk2, sizeof(spk2) / sizeof(spk2[0]));
        rc = rc ? rc : settle(d, P1_SPK);
        rc = rc ? rc : settle(d, P1_SPR);
    } else if (!rc) {
        rc = run(d, spk, sizeof(spk) / sizeof(spk[0]));
        rc = rc ? rc : settle(d, P1_SPK);
    }
    /* The DACs on (soft-stepping), then unmuted by the volume (§6.3.10.14 step 5). */
    return rc ? rc : wr(d, 0, P0_DAC_PATH, 0xD4);
}

int dac3100_stop(dac3100_t *d)
{
    int rc = wr(d, 0, P0_DAC_MUTE, 0x0C);
    if (rc) {
        return rc;
    }
    d->bus.wait_ms(d->bus.ctx, 20); /* the soft-stepped mute down, with the clocks still on */
    static const step_t s[] = {
        {0, P0_DAC_PATH, 0x14}, /* DACs off, paths as at reset */
        {1, P1_HP_DRV, 0x04},
        {1, P1_SPK_AMP, 0x06},
        {0, P0_NDAC, 0x08},
        {0, P0_MDAC, 0x02},
        {0, P0_PLL_PR, 0x11}, /* the PLL last (§6.3.11.1) */
    };
    return run(d, s, sizeof(s) / sizeof(s[0]));
}

/* ---- The jack ------------------------------------------------------------------------------- */

int dac3100_jack_watch(dac3100_t *d, bool on)
{
    const step_t s[] = {
        {0, P0_HEADSET, (uint8_t)(on ? 0x88 : 0x00)}, /* enable, 64 ms debounce (010) */
        {0, P0_INT1, (uint8_t)(on ? 0x80 : 0x00)},    /* insertion/removal, one pulse */
        {0, P0_GPIO1, (uint8_t)(on ? 0x14 : 0x00)},   /* GPIO1 = INT1 (0101), or off */
    };
    return run(d, s, sizeof(s) / sizeof(s[0]));
}

int dac3100_jack(dac3100_t *d, bool *in)
{
    uint8_t sticky, now;
    int rc = rd(d, 0, P0_FLAGS_STICKY, &sticky);
    rc = rc ? rc : rd(d, 0, P0_FLAGS, &now);
    if (!rc && in) {
        *in = (now & 0x10) != 0;
    }
    return rc;
}
