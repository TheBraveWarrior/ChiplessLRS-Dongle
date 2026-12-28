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
uint32_t lora_cycles[4], lora_wrong; /* sums, blanking and chirp, FFT, search */
#define MARK(n) (lora_cycles[n] += esp_cpu_get_cycle_count() - mark, mark = esp_cpu_get_cycle_count())
#else
#define MARK(n) ((void)0)
#endif

#define CHIPS   64
#define TURN    1024 /* table steps in a circle */
#define SPAN    20
#define DATA_AT (LORA_PREAMBLE + 2) /* symbols before the downchirps */

static int16_t cosine[TURN]; /* Q14 */
static uint8_t reversed[CHIPS];
static int32_t table_cfo;
typedef struct { int16_t re, im; } ci16_t;
typedef struct { int32_t re, im; } ci32_t;
static ci16_t ups[CHIPS], downs[CHIPS], twiddle[CHIPS / 2];

static ci16_t unit(int32_t phase) {
    return (ci16_t){cosine[phase & (TURN - 1)], cosine[(phase - TURN / 4) & (TURN - 1)]};
}
static void set_cfo(int32_t cfo) {
    if (cfo == table_cfo) return;
    table_cfo = cfo;
    for (int t = 0; t < CHIPS; t++) {
        const int chirp = 8 * t * t - 512 * t, carrier = -(cfo * t) / 16;
        ups[t] = unit(carrier - chirp);
        downs[t] = unit(carrier + chirp);
    }
}
void lora_init(void) {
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
#define LEVEL_ZERO   674
#define CHIRP_SHIFT  12
#define BIN(v)       (v)
#define transform(x) ((void)s3_fft2r_sc16_rnd(&(x)->re, CHIPS, dsps_fft_w_table_sc16))
#else
typedef ci32_t bin_t;
#define WEIGHTED     0
#define ROBUST       0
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
    return !(i & 2) ? (!(i & 1) ? (ci32_t){re, im} : (ci32_t){im, -re})
                    : (!(i & 1) ? (ci32_t){-re, -im} : (ci32_t){-im, re});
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

typedef struct {
    int bin;         /* -1 outside the record */
    int32_t level;   /* 1/16 dB */
    int32_t peak;    /* 1/256 bins, only if asked for */
    int32_t quality; /* percent of the energy */
} symbol_t;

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

static symbol_t IRAM_ATTR symbol(const uint32_t *iq, uint32_t n, int32_t at, bool down, bool fine) {
    ci32_t x[CHIPS];
    bin_t y[CHIPS] __attribute__((aligned(16)));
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

/* The packet being decoded, between lora_track_begin and lora_track_end. */
static struct {
    uint8_t value[LORA_DATA];
    int32_t at, quality, level;
} track;

static void IRAM_ATTR data_symbols(const uint32_t *iq, uint32_t n, lora_packet_t *p) {
    for (; p->symbols < LORA_DATA; p->symbols++, track.at += LORA_SYMBOL) {
        const symbol_t s = symbol(iq, n, track.at, false, false);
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
    const symbol_t a = symbol(iq, n, up, false, true), b = symbol(iq, n, up + LORA_SYMBOL, false, true);
    const int32_t ea = around(a.peak - 256), eb = around(b.peak - 256);
    const bool pair = a.quality > 25 && b.quality > 25 && absolute(ea - eb) < 256; /* may be further off */
    const int32_t most = (pair ? 12 : 3) * 256;
    const bool ga = a.bin >= 0 && a.quality > 25 && absolute(ea) < most;
    const bool gb = b.bin >= 0 && b.quality > 25 && absolute(eb) < most;
    int32_t late = ga && gb ? (ea + eb) / 2 : ga ? ea : gb ? eb : 0;
    /* A downchirp moves the other way, which tells a drifting carrier from a drifting clock. */
    if (ga && gb && absolute(ea - eb) < 128) {
        const symbol_t d = symbol(iq, n, down + LORA_SYMBOL, true, true);
        const int32_t ed = around(d.peak);
        if (d.bin >= 0 && d.quality > 40 && absolute(ed) < 12 * 256) {
            const int32_t carrier = (late + ed) / 2;
            late -= carrier;
            p->cfo += carrier / 4;
        }
    }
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
    unpack(track.value, p);
    return true;
}
bool lora_track(const uint32_t *iq, uint32_t n, lora_packet_t *p) {
    lora_track_begin(iq, n, p);
    return lora_track_end(iq, n, p);
}

/* The next run of three equal upchirps from *at on, seen through windows of one symbol. */
static bool run_of_ups(const uint32_t *iq, uint32_t n, int32_t *at, int32_t *peak) {
    symbol_t before[2] = {{.bin = -1}, {.bin = -1}};
    for (;; *at += LORA_SYMBOL) {
        const symbol_t s = symbol(iq, n, *at, false, true);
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
        const symbol_t a = symbol(iq, n, at, false, true);
        if (a.bin < 0) return false;
        if (absolute(around(a.peak - 8 * 256)) > 500) continue;
        const symbol_t b = symbol(iq, n, at + LORA_SYMBOL, false, true);
        if (absolute(around(b.peak - 16 * 256)) < 500) break;
    }
    /* Upchirps read zero here, so downchirps read twice the carrier offset. */
    const symbol_t c = symbol(iq, n, at + 2 * LORA_SYMBOL, true, true);
    const symbol_t d = symbol(iq, n, at + 3 * LORA_SYMBOL, true, true);
    if (c.bin < 0 || d.bin < 0) return false;
    p->cfo = around(c.quality > d.quality ? c.peak : d.peak) / 2;
    p->start = at + p->cfo - LORA_PREAMBLE * LORA_SYMBOL;
    return lora_track(iq, n, p);
}
