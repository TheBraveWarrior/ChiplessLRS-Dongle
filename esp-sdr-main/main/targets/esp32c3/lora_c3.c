/* See lora_c3.h. Each chip is one sum over 20 samples, which filters and shifts the channel from
 * 4 MHz to zero at once. The sums sit on whole chips from the symbol start: a chirp that wraps
 * then keeps its phase, and a 64-point FFT collects all of its energy in one bin. That needs the
 * carrier offset and the time separately, which upchirps and downchirps together give. */
#include "lora_c3.h"

#include <math.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define IRAM_ATTR
#endif
#if CONFIG_IDF_TARGET_ESP32S3
#include "s3_chips.h"
#endif
#ifdef LORA_PROFILE
#include "esp_cpu.h"
uint8_t lora_seen[4][32]; /* of the last packet by symbol: quality, gain, size / 4, blanked chips */
unsigned lora_seen_at = 31;
int32_t lora_marks[5]; /* errors of the two upchirps, their qualities, carrier */
uint32_t lora_won[4]; /* packets decoded: 1 with soft bits, 2 with plain ones */
uint32_t lora_cycles[4], lora_wrong; /* sums, blanking and chirp, FFT, search */
#define MARK(n) (lora_cycles[n] += esp_cpu_get_cycle_count() - mark, mark = esp_cpu_get_cycle_count())
#else
#define MARK(n) ((void)0)
#endif

#define CHIPS   64
#define TURN    1024 /* table steps in a circle */
#define SPAN    20
#define FAR     (SOFT ? 20 : 12) /* chips */
#define DATA_AT (LORA_PREAMBLE + 2) /* symbols before the downchirps */

static int16_t cosine[TURN]; /* Q14 */
static uint8_t reversed[CHIPS];
static int32_t table_cfo;
static bool mirror; /* decode the conjugate, whose carrier offset is the negative one */
typedef struct { int16_t re, im; } ci16_t;
typedef struct { int32_t re, im; } ci32_t;
static ci16_t ups[CHIPS], downs[CHIPS], twiddle[CHIPS / 2];

static ci16_t unit(int32_t phase) {
    return (ci16_t){cosine[phase & (TURN - 1)], cosine[(phase - TURN / 4) & (TURN - 1)]};
}
static void set_cfo(int32_t cfo) {
    if (mirror) cfo = -cfo;
    if (cfo == table_cfo) return;
    table_cfo = cfo;
    for (int t = 0; t < CHIPS; t++) {
        const int chirp = 8 * t * t - 512 * t, carrier = -(cfo * t) / 16;
        ups[t] = unit(carrier - chirp);
        downs[t] = unit(carrier + chirp);
    }
}
void lora_init(bool mirrored) {
    mirror = mirrored;
    for (int i = 0; i < TURN; i++) cosine[i] = (int16_t)lrintf(16384 * cosf(6.2831853f * i / TURN));
    for (int i = 0; i < CHIPS; i++) {
        int r = 0;
        for (int b = 0; b < 6; b++) r |= (i >> b & 1) << (5 - b);
        reversed[i] = (uint8_t)r;
        if (i < CHIPS / 2) twiddle[i] = unit(-16 * i);
    }
    table_cfo = 1;
    set_cfo(0);
}

/* Decimation in frequency: natural order in, bit-reversed out. Inputs below 4096. */
static void IRAM_ATTR __attribute__((unused)) fft64(ci32_t *x) {
    for (int half = 32, stride = 1; half >= 4; half >>= 1, stride <<= 1)
        for (int k = 0; k < half; k++) {
            const int32_t wr = twiddle[k * stride].re, wi = twiddle[k * stride].im;
            for (ci32_t *a = x + k; a < x + CHIPS; a += 2 * half) {
                ci32_t *b = a + half;
                const int32_t re = a->re - b->re, im = a->im - b->im;
                a->re += b->re;
                a->im += b->im;
                b->re = (re * wr - im * wi) >> 14;
                b->im = (re * wi + im * wr) >> 14;
            }
        }
    for (ci32_t *a = x; a < x + CHIPS; a += 4) {
        const int32_t sr = a[0].re + a[2].re, si = a[0].im + a[2].im, dr = a[0].re - a[2].re, di = a[0].im - a[2].im;
        const int32_t tr = a[1].re + a[3].re, ti = a[1].im + a[3].im, er = a[1].re - a[3].re, ei = a[1].im - a[3].im;
        a[0] = (ci32_t){sr + tr, si + ti};
        a[1] = (ci32_t){sr - tr, si - ti};
        a[2] = (ci32_t){dr + ei, di - er};
        a[3] = (ci32_t){dr - ei, di + er};
    }
}

#if CONFIG_IDF_TARGET_ESP32S3
/* The vector FFT divides by 64, so its input is 4 times larger to give the results of fft64 / 16. */
extern int16_t *dsps_fft_w_table_sc16; /* filled by ring_capture_init */
extern int s3_fft2r_sc16_rnd(int16_t *data, int n, int16_t *w);
typedef ci16_t bin_t;
/* Time for a better filter, with the weights 1 2 2 2 1 for the groups of four samples, and for a
 * blanking limit that bursts do not raise. Of 813 packets near Wi-Fi these found 761, without
 * them 640. */
#define WEIGHTED     1
#define ROBUST       1
#define SOFT         1 /* see soften */
#define LEVEL_ZERO   674
#define CHIRP_SHIFT  12
#define BIN(v)       (v)
#define transform(x) ((void)s3_fft2r_sc16_rnd(&(x)->re, CHIPS, dsps_fft_w_table_sc16))
#else
typedef ci32_t bin_t;
#define WEIGHTED     0
#define ROBUST       0
#define SOFT         0
#define LEVEL_ZERO   609
#define CHIRP_SHIFT  14
#define BIN(v)       ((v) >> 4)
#define transform(x) fft64(x)
#endif

static uint32_t root(uint32_t v) {
    uint32_t r = 0;
    for (uint32_t bit = 1u << 30; bit; bit >>= 2) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else
            r >>= 1;
    }
    return r;
}
static inline int32_t size(ci32_t v) { /* magnitude within 7% */
    const int32_t a = v.re < 0 ? -v.re : v.re, b = v.im < 0 ? -v.im : v.im;
    return a > b ? a + (3 * b >> 3) : b + (3 * a >> 3);
}

/* The channel is a quarter of the sample rate up, so the phase of a chip depends on i % 4. */
static inline ci32_t turned(uint32_t i, int32_t re, int32_t im) {
    ci32_t v = !(i & 2) ? (!(i & 1) ? (ci32_t){re, im} : (ci32_t){im, -re})
                        : (!(i & 1) ? (ci32_t){-re, -im} : (ci32_t){-im, re});
    if (mirror) v.im = -v.im;
    return v;
}

int32_t lora_decibel(uint32_t v) {
    const int top = 31 - __builtin_clz(v);
    const uint32_t part = top > 8 ? v >> (top - 8) : v << (8 - top); /* 256 to 511 */
    return (int32_t)((top * 256 + (int32_t)part - 256) * 49321 >> 18);
}
/* Receiver gain in 1/16 dB with an arbitrary zero, from the index in bits 20 to 27 of a sample.
 * Measured on one board with the packets of a transmitter at a fixed gain, every fourth index
 * from 2 to 78. The course between 30 and 34, where the front end switches, is assumed. */
static int32_t gain_level(uint32_t index) {
    const int32_t g = (int32_t)index;
    return g <= 30 ? 805 - 149 * (30 - g) / 10 : g < 34 ? 805 - 25 * (g - 30) / 2 : 755 + 155 * (g - 34) / 10;
}

int lora_gain(int32_t level, int least, int most) {
    const int32_t size = 480; /* 30 dB: about 32 of 512 counts, so that stronger neighbours fit too */
    while (least < most && gain_level((uint32_t)least) + level < size) least++;
    return least;
}

typedef struct {
    int bin;         /* -1 outside the record */
    int32_t level;   /* 1/16 dB */
    int32_t peak;    /* 1/256 bins, only if asked for */
    int32_t quality; /* percent of the energy */
} symbol_t;

/* FFT output of a data symbol, for a closer look at the packets that need it. */
typedef struct {
    bin_t y[CHIPS] __attribute__((aligned(16)));
    uint32_t total; /* energy */
} power_t;

/* How sure is each data bit of a symbol? The difference between the strongest bins with a 1 and
 * with a 0, in 1/1024 of the energy. Interference leaves no clear bin, so that symbol has little
 * weight and the code can fill in three lost bits of eight. With plain bits it corrects only one.
 * The symbols are taken as that many bins too high. */
static void IRAM_ATTR __attribute__((unused)) soften(const power_t *p, int high, int16_t soft[6]) {
    uint32_t m[CHIPS];
    const int32_t unit = (int32_t)(p->total / 1024 + 1);
    for (int k = 0; k < CHIPS; k++) {
        const bin_t v = p->y[reversed[(k + 1 + high) & 63]];
        const int32_t re = BIN(v.re), im = BIN(v.im);
        m[k ^ k >> 1] = (uint32_t)(re * re + im * im);
    }
    for (int b = 5; b >= 0; b--) { /* then without this bit */
        const int half = 1 << b;
        uint32_t zero = 0, one = 0;
        for (int k = 0; k < half; k++) {
            const uint32_t u = m[k], v = m[k + half];
            if (u > zero) zero = u;
            if (v > one) one = v;
            if (v > u) m[k] = v;
        }
        soft[b] = (int16_t)((int32_t)(one - zero) / unit);
    }
}

/* The filtered chips of the symbol that starts at sample i and rest / 13. Returns the sum of their
 * sizes. */
static int32_t IRAM_ATTR __attribute__((unused)) chips_plain(const uint32_t *iq, uint32_t i, uint32_t rest, ci32_t *x) {
    int32_t sum = 0;
    for (int t = 0; t < CHIPS; t++) {
        const uint32_t *w = iq + i;
        const uint32_t flip = 0x80200, mask_q = 0xffc00;
        int32_t i0 = 0, q0 = 0, i1 = 0, q1 = 0;
        for (int g = 0; g < SPAN / 4; g++, w += 4) {
            const uint32_t a = w[0] ^ flip, b = w[1] ^ flip, c = w[2] ^ flip, d = w[3] ^ flip;
            const int32_t weight = WEIGHTED && g > 0 && g < SPAN / 4 - 1 ? 2 : 1;
            i0 += weight * ((int32_t)(a & 0x3ff) - (int32_t)(c & 0x3ff));
            q0 += weight * ((int32_t)(a & mask_q) - (int32_t)(c & mask_q));
            i1 += weight * ((int32_t)(b & 0x3ff) - (int32_t)(d & 0x3ff));
            q1 += weight * ((int32_t)(b & mask_q) - (int32_t)(d & mask_q));
        }
        x[t] = turned(i, i0 - (q1 >> 10), -(q0 >> 10) - i1);
        sum += size(x[t]);
        i += 19;
        rest += 9;
        if (rest >= 13) {
            rest -= 13;
            i++;
        }
    }
    return sum;
}
#if CONFIG_IDF_TARGET_ESP32S3
/* The same with the vector unit, four samples at a time. */
static int32_t IRAM_ATTR chips_vector(const uint32_t *iq, uint32_t i, uint32_t rest, ci32_t *x) {
    int32_t lanes[8] __attribute__((aligned(16)));
    int32_t sum = 0;
    s3_chips_begin();
    for (int t = 0; t < CHIPS; t++) {
        s3_chip(iq + i, lanes);
        const int32_t i02 = lanes[0] - lanes[2], i13 = lanes[1] - lanes[3];
        const int32_t q02 = lanes[4] - lanes[6], q13 = lanes[5] - lanes[7];
        x[t] = turned(i, i02 - q13, -q02 - i13);
        sum += size(x[t]);
        i += 19;
        rest += 9;
        if (rest >= 13) {
            rest -= 13;
            i++;
        }
    }
    return sum;
}
#define chips chips_vector
#else
#define chips chips_plain
#endif

static symbol_t IRAM_ATTR symbol(const uint32_t *iq, uint32_t n, int32_t at, bool down, bool fine, power_t *power) {
    ci32_t x[CHIPS];
    bin_t own[CHIPS] __attribute__((aligned(16))), *const y = power ? power->y : own;
    symbol_t s = {.bin = -1};
    at += 6; /* round */
    if (at < 13 * SPAN / 2) return s;
    uint32_t i = (uint32_t)at / 13, rest = (uint32_t)at % 13;
    i -= SPAN / 2;
    if (i + CHIPS * 20 + SPAN > n) return s;

    const uint32_t gain = iq[i + CHIPS * 10] >> 20 & 255; /* in the middle: it may change in a packet */
    int32_t top = 0;
#ifdef LORA_PROFILE
    uint32_t mark = esp_cpu_get_cycle_count();
#endif
    const int32_t sum = chips(iq, i, rest, x);
    MARK(0);
#if defined(LORA_PROFILE) && CONFIG_IDF_TARGET_ESP32S3
    static unsigned turn;
    if (++turn % 64 == 0) { /* now and then: the check takes as long as the plain version */
        static ci32_t y[CHIPS];
        if (chips_plain(iq, i, rest, y) != sum || memcmp(x, y, sizeof(y))) lora_wrong++;
        mark = esp_cpu_get_cycle_count();
    }
#endif
    /* Blank impulses, then use the full range of the FFT. */
    int32_t limit = sum * 5 / (2 * CHIPS);
    if (ROBUST) {
        /* A strong burst raises the mean. What lies below it is mostly the signal. */
        const int32_t mean = sum / CHIPS;
        int32_t low = 0, count = 1;
        for (int t = 0; t < CHIPS; t++) {
            const int32_t m = size(x[t]);
            if (m <= mean) {
                low += m;
                count++;
            }
        }
        limit = low * 5 / (2 * count);
    }
    for (int t = 0; t < CHIPS; t++) {
        const int32_t m = size(x[t]);
        if (m > limit)
            x[t] = (ci32_t){0, 0};
        else if (m > top)
            top = m;
    }
#ifdef LORA_PROFILE
    lora_seen[1][lora_seen_at] = (uint8_t)gain;
    lora_seen[2][lora_seen_at] = (uint8_t)(top / 32 > 255 ? 255 : top / 32);
    lora_seen[3][lora_seen_at] = 0;
    for (int t = 0; t < CHIPS; t++) lora_seen[3][lora_seen_at] += !x[t].re && !x[t].im;
#endif
    int left = 0, right = 0;
    while (top << left < 1800 && left < 10) left++;
    while (top >> right > 3600) right++;
    const ci16_t *chirp = down ? downs : ups;
    const int shift = CHIRP_SHIFT - left + right; /* at least 2 */
    for (int t = 0; t < CHIPS; t++) {
        const int32_t re = x[t].re, im = x[t].im;
        y[t].re = (re * chirp[t].re - im * chirp[t].im) >> shift;
        y[t].im = (re * chirp[t].im + im * chirp[t].re) >> shift;
    }
    MARK(1);
    transform(y);
    MARK(2);
    uint32_t best = 0, total = 1;
    int at_best = 0;
    for (int k = 0; k < CHIPS; k++) {
        const int32_t re = BIN(y[k].re), im = BIN(y[k].im);
        const uint32_t p = (uint32_t)(re * re + im * im);
        total += p;
        if (p > best) {
            best = p;
            at_best = k;
        }
    }
    MARK(3);
    s.bin = reversed[at_best];
    /* The best bin is (80 * amplitude * 2^(left - right))^2: 38.06 and 6.02 dB. Weights add 4.08. */
    s.level = lora_decibel(best | 1) - LEVEL_ZERO - (left - right) * 9633 / 100 - gain_level(gain);
    s.quality = (int32_t)(best / (total / 100 + 1));
    if (power) power->total = total;
    if (fine) {
        const bin_t l = y[reversed[(s.bin - 1) & 63]], r = y[reversed[(s.bin + 1) & 63]], c = y[at_best];
#define MAG(v) ((int32_t)root((uint32_t)(BIN((v).re) * BIN((v).re) + BIN((v).im) * BIN((v).im))))
        const int32_t a = MAG(l), b = MAG(r), m = MAG(c);
        s.peak = 256 * s.bin + (b > a ? 256 * b / (b + m + 1) : -256 * a / (a + m + 1));
    }
    return s;
}

/* Signed distance on the circle of 64 bins, in 1/256 bins. */
static int32_t around(int32_t d) { return ((d + 32 * 256) & (64 * 256 - 1)) - 32 * 256; }
static inline int32_t absolute(int32_t v) { return v < 0 ? -v : v; }

static const uint8_t codes[16] = {0x00, 0xd1, 0x72, 0xa3, 0xb4, 0x65, 0xc6, 0x17,
                                  0xe8, 0x39, 0x9a, 0x4b, 0x5c, 0x8d, 0x2e, 0xff};
static const uint8_t whitening[LORA_BYTES] = {0xff, 0xfe, 0xfc, 0xf8, 0xf0, 0xe1, 0xc2, 0x85};

/* Gray-coded symbols to one bit stream, in which codeword k has the bits k, k + 16, ... */
static void unpack(const uint8_t *value, lora_packet_t *p) {
    uint16_t word[8] = {0}, known[8] = {0};
    for (unsigned i = 0, at = 0; i < p->symbols; i++) {
        unsigned v = (value[i] - 1u) & 63;
        v ^= v >> 1;
        for (unsigned b = 0; b < 6 && at < 128; b++, at++) {
            known[at / 16] |= (uint16_t)(1u << at % 16);
            word[at / 16] |= (uint16_t)((v >> b & 1) << at % 16);
        }
    }
    memset(p->data, 0, sizeof(p->data));
    p->fixed = p->failed = 0;
    for (unsigned k = 0; k < 16; k++) {
        unsigned w = 0, m = 0, best = 0, distance = 99;
        bool tie = false;
        for (unsigned j = 0; j < 8; j++) {
            w |= (word[j] >> k & 1u) << j;
            m |= (known[j] >> k & 1u) << j;
        }
        for (unsigned d = 0; d < 16 && distance; d++) {
            unsigned miss = 0;
            for (unsigned x = (codes[d] ^ w) & m; x; x &= x - 1) miss++;
            tie = miss == distance || (tie && miss > distance);
            if (miss < distance) {
                distance = miss;
                best = d;
            }
        }
        p->fixed += distance;
        p->failed += tie;
        p->data[k / 2] |= (uint8_t)(best << (k & 1 ? 4 : 0));
    }
    for (unsigned i = 0; i < LORA_BYTES; i++) p->data[i] ^= whitening[i];
}

void lora_encode(const uint8_t data[LORA_BYTES], uint8_t symbols[LORA_DATA]) {
    memset(symbols, 0, LORA_DATA);
    for (unsigned k = 0; k < 16; k++) {
        const unsigned code = codes[(data[k / 2] ^ whitening[k / 2]) >> 4 * (k & 1) & 15];
        for (unsigned j = 0, at = k; j < 8; j++, at += 16) symbols[at / 6] |= (uint8_t)((code >> j & 1) << at % 6);
    }
    for (unsigned i = 0; i < LORA_DATA; i++) {
        unsigned v = symbols[i];
        v ^= v >> 1;
        v ^= v >> 2;
        v ^= v >> 4;
        symbols[i] = (uint8_t)((v + 1) & 63);
    }
}

/* The same with the certainty of each bit. A nibble is the codeword that fits best. The result is
 * only valid if enough symbols were received just as it would be sent. Of 21, noise reaches 10 often
 * and 13 once in about 1000 times, and then the CRC is still to pass. */
#define AGREE 13
static void __attribute__((unused)) unpack_soft(const uint8_t *value, const power_t *power, int high, lora_packet_t *p) {
    int32_t bit[16][8] = {{0}};
    for (unsigned i = 0, at = 0; i < p->symbols; i++) {
        int16_t soft[6];
        soften(&power[i], high, soft);
        for (unsigned b = 0; b < 6 && at < 128; b++, at++) bit[at % 16][at / 16] = soft[b];
    }
    for (unsigned k = 0; k < 16; k++) {
        int32_t most = INT32_MIN;
        unsigned best = 0;
        for (unsigned d = 0; d < 16; d++) {
            int32_t fit = 0;
            for (unsigned j = 0; j < 8; j++) fit += codes[d] >> j & 1 ? bit[k][j] : -bit[k][j];
            if (fit > most) {
                most = fit;
                best = d;
            }
        }
        if (k & 1)
            p->data[k / 2] |= (uint8_t)(best << 4);
        else
            p->data[k / 2] = (uint8_t)best;
    }
    for (unsigned i = 0; i < LORA_BYTES; i++) p->data[i] ^= whitening[i];
    uint8_t sent[LORA_DATA];
    lora_encode(p->data, sent);
    unsigned agree = 0;
    for (unsigned i = 0; i < p->symbols && i < 21; i++) agree += sent[i] == ((value[i] - high) & 63); /* the last holds 2 bits */
    p->fixed = (uint8_t)((p->symbols < 21 ? p->symbols : 21) - agree);
    p->failed = agree < AGREE;
}

/* The packet being decoded, between lora_track_begin and lora_track_end. */
static struct {
    uint8_t value[LORA_DATA];
    int32_t at, quality, level;
    bool sure; /* the upchirps gave the time */
#if SOFT
    power_t power[LORA_DATA];
#endif
} track;

#if SOFT
#define POWER_OF(i) &track.power[i]
#else
#define POWER_OF(i) NULL
#endif
static void IRAM_ATTR data_symbols(const uint32_t *iq, uint32_t n, lora_packet_t *p) {
    for (; p->symbols < LORA_DATA; p->symbols++, track.at += LORA_SYMBOL) {
#ifdef LORA_PROFILE
        lora_seen_at = p->symbols;
#endif
        const symbol_t s = symbol(iq, n, track.at, false, false, POWER_OF(p->symbols));
#ifdef LORA_PROFILE
        lora_seen[0][lora_seen_at] = (uint8_t)s.quality;
        lora_seen_at = 31;
#endif
        if (s.bin < 0) break;
        track.value[p->symbols] = (uint8_t)s.bin;
        track.quality += s.quality;
        track.level += s.level;
    }
}

void IRAM_ATTR lora_track_begin(const uint32_t *iq, uint32_t n, lora_packet_t *p) {
    const int32_t down = p->start + DATA_AT * LORA_SYMBOL, up = down + 9 * LORA_SYMBOL / 4;
    set_cfo(p->cfo);
    /* Two upchirps of value 1 follow the downchirps. Without a clear pair keep the given time. */
    const symbol_t a = symbol(iq, n, up, false, true, NULL), b = symbol(iq, n, up + LORA_SYMBOL, false, true, NULL);
    const int32_t ea = around(a.peak - 256), eb = around(b.peak - 256);
#ifdef LORA_PROFILE
    lora_marks[0] = ea, lora_marks[1] = eb, lora_marks[2] = a.quality, lora_marks[3] = b.quality, lora_marks[4] = p->cfo;
#endif
    /* A pair may be further off: a transmitter that has just listened is up to 20 us late. Two that
     * agree this well are no accident, even under interference. */
    const bool pair = (a.quality > 25 && b.quality > 25 && absolute(ea - eb) < 256) ||
                      (SOFT && a.quality > 8 && b.quality > 8 && absolute(ea - eb) < 80);
    const int32_t most = (pair ? FAR : 3) * 256, alone = SOFT ? 5 * 256 : most; /* a clear one */
    const int32_t least = pair ? 8 : 25;
    const bool ga = a.bin >= 0 && a.quality > least && absolute(ea) < (a.quality > 50 && !pair ? alone : most);
    const bool gb = b.bin >= 0 && b.quality > least && absolute(eb) < (b.quality > 50 && !pair ? alone : most);
    int32_t late = ga && gb ? (ea + eb) / 2 : ga ? ea : gb ? eb : 0;
    /* A downchirp moves the other way, which tells a drifting carrier from a drifting clock. */
    if (ga && gb && absolute(ea - eb) < 128) {
        const symbol_t d = symbol(iq, n, down + LORA_SYMBOL, true, true, NULL);
        const int32_t ed = around(d.peak);
        if (d.bin >= 0 && d.quality > 40 && absolute(ed) < FAR * 256) {
            const int32_t carrier = (late + ed) / 2;
            late -= carrier;
            p->cfo += mirror ? -carrier / 4 : carrier / 4;
        }
    }
    track.sure = ga && gb && pair;
#if SOFT
    if (!track.sure) {
        /* Data symbols are whole bins, so what is left over is the time, up to whole chips. */
        int32_t re = 0, im = 0;
        for (int k = 2; k < 8; k++) {
            const symbol_t d = symbol(iq, n, up + k * LORA_SYMBOL, false, true, NULL);
            if (d.bin < 0) break;
            const ci16_t u = unit(4 * (d.peak - late));
            re += u.re * d.quality >> 6;
            im += u.im * d.quality >> 6;
        }
        /* The angle in 1/256 circles, within 2 */
        const int32_t x = absolute(re), y = absolute(im), low = x < y ? x : y, high = x < y ? y : x;
        int32_t angle = high ? 41 * low / high - 9 * (low * 16 / high) * (low * 16 / high) / 256 : 0;
        if (y > x) angle = 64 - angle;
        if (re < 0) angle = 128 - angle;
        late += im < 0 ? -angle : angle;
    }
#endif
    p->start -= late;
    track.at = up - late + 2 * LORA_SYMBOL;
    track.quality = track.level = 0;
    p->symbols = 0;
    data_symbols(iq, n, p);
}
bool IRAM_ATTR lora_track_end(const uint32_t *iq, uint32_t n, lora_packet_t *p) {
    data_symbols(iq, n, p);
    if (p->symbols < 11) return false; /* these hold all 64 data bits */
    p->quality = (uint8_t)(track.quality / p->symbols);
    p->level = (int16_t)(track.level / p->symbols);
#if SOFT
    /* Without a clear marker the time may be off by whole chips, which moves all symbols alike. */
    static const int8_t tries[] = {0, 1, -1, 2, -2};
    /* Most packets are fine, and the soft bits take 0.2 ms, too long before some hops. */
    unpack(track.value, p);
    if (!p->failed && p->fixed <= 2) return true;
    unpack_soft(track.value, track.power, 0, p);
    if (!track.sure && p->fixed > 4 && p->quality > 25) { /* one chip off still fits many symbols: take the best */
        lora_packet_t best = *p;
        for (unsigned i = 1; i < sizeof(tries) && best.fixed > 4; i++) {
            unpack_soft(track.value, track.power, tries[i], p);
            if (p->fixed >= best.fixed) continue;
            best = *p;
            best.start -= tries[i] * 256; /* p->start stays as it was */
        }
        *p = best;
    }
#else
    unpack(track.value, p);
#endif
    return true;
}
#ifdef LORA_PROFILE
void lora_plain(lora_packet_t *p) { unpack(track.value, p); }
#endif
bool lora_track(const uint32_t *iq, uint32_t n, lora_packet_t *p) {
    lora_track_begin(iq, n, p);
    return lora_track_end(iq, n, p);
}

/* The next run of three equal upchirps from *at on, seen through windows of one symbol. */
static bool run_of_ups(const uint32_t *iq, uint32_t n, int32_t *at, int32_t *peak) {
    symbol_t before[2] = {{.bin = -1}, {.bin = -1}};
    for (;; *at += LORA_SYMBOL) {
        const symbol_t s = symbol(iq, n, *at, false, true, NULL);
        if (s.bin < 0) return false;
        if (s.quality > 25 && before[0].quality > 25 && before[1].quality > 25 &&
            absolute(around(s.peak - before[0].peak)) < 200 && absolute(around(s.peak - before[1].peak)) < 200) {
            *peak = s.peak;
            return true;
        }
        before[1] = before[0];
        before[0] = s;
    }
}

bool lora_preamble(const uint32_t *iq, uint32_t n, int32_t *boundary) {
    int32_t at = 140, peak;
    set_cfo(0);
    if (!run_of_ups(iq, n, &at, &peak)) return false;
    *boundary = at - peak;
    return true;
}

bool lora_find(const uint32_t *iq, uint32_t n, int32_t boundary, lora_packet_t *p) {
    int32_t at = boundary % LORA_SYMBOL;
    set_cfo(0);
    while (at < 140) at += LORA_SYMBOL;
    for (unsigned i = 0;; i++, at += LORA_SYMBOL) {
        if (i > LORA_PREAMBLE + 3) return false;
        const symbol_t a = symbol(iq, n, at, false, true, NULL);
        if (a.bin < 0) return false;
        if (absolute(around(a.peak - 8 * 256)) > 500) continue;
        const symbol_t b = symbol(iq, n, at + LORA_SYMBOL, false, true, NULL);
        if (absolute(around(b.peak - 16 * 256)) < 500) break;
    }
    /* Upchirps read zero here, so downchirps read twice the carrier offset. */
    const symbol_t c = symbol(iq, n, at + 2 * LORA_SYMBOL, true, true, NULL);
    const symbol_t d = symbol(iq, n, at + 3 * LORA_SYMBOL, true, true, NULL);
    if (c.bin < 0 || d.bin < 0) return false;
    const int32_t cfo = around(c.quality > d.quality ? c.peak : d.peak) / 2;
    p->cfo = mirror ? -cfo : cfo;
    p->start = at + cfo - LORA_PREAMBLE * LORA_SYMBOL;
    return lora_track(iq, n, p);
}
