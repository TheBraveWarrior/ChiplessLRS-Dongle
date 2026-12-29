/* Transmits an SF6 packet from the ESP32-C3 or the ESP32-S3, whose tone generators are the same.
 * Included by elrs_c3.h or elrs_port_s3.h.
 *
 * The chip has no path for 3.3 ms of samples, but its PHY library has a tone generator for
 * calibration. A LoRa chirp is a tone that sweeps, so the CPU steps the generator through each
 * chirp, about 3 times per us. What rounding to its steps of 39.0625 kHz leaves is carried into
 * the next one. The LO stays where it is for receiving, 4 MHz below the channel; a weak carrier
 * is radiated there meanwhile. The register use follows ESP-Transmit (esp32-iq-tx) for the S3. */
#include "esp_attr.h"
#include "esp_cpu.h"
#include "lora_c3.h"

/* Attenuation in 1/4 dB. The library takes it as a signed byte, and 0 is full power. */
#define LORA_TX_ATTENUATION 80
#define LORA_TX_TONE        0x60006040u /* step / 4 in bits 0 to 9, enable in bit 18 */
#define LORA_TX_TONE_LOW    0x60006050u /* step % 4 */
#define LORA_TX_ENABLE      (1u << 18)
#define LORA_TX_FINE        (1u << 29) /* the generator has 12-bit steps */

extern void txcal_debuge_mode(void);
extern void txcal_work_mode(void);
extern void start_tx_tone_step(int, int, int, int, int, int);
#if CONFIG_IDF_TARGET_ESP32S3
extern void ram_set_txcap_reg(const uint8_t *table, unsigned wifi_channel);
#define rom_set_txcap_reg ram_set_txcap_reg /* the PHY library replaces the one in ROM */
#else
extern void rom_set_txcap_reg(const uint8_t *table, unsigned wifi_channel);
#endif
extern uint8_t phy_param[];

/* Symbols of 64 / 812.5 kHz in 1/64 CPU cycles, and 2^32 / cycles of a symbol. */
#if CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ == 240
#define LORA_TX_SYMBOL  1209895u
#define LORA_TX_QUARTER 302474u
#define LORA_TX_SLOPE   227192u
#elif CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ == 160
#define LORA_TX_SYMBOL  806597u
#define LORA_TX_QUARTER 201649u
#define LORA_TX_SLOPE   340787u
#else
#error "lora_tx.h: unknown CPU frequency"
#endif

static uint32_t lora_tx_tone, lora_tx_low; /* the registers without the step */

/* From receiving to ready to send, in about 50 us. The LO must be tuned. False if the generator
 * is not as expected. lora_tx_end is needed either way. */
static bool lora_tx_begin(unsigned mhz) {
    txcal_debuge_mode();
    /* phy_set_freq leaves the output stage tuned for the last Wi-Fi channel, which costs up to
     * 9 dB. The library keeps the values for all channels here. */
    const unsigned wifi = mhz < 2412 ? 1 : (mhz - 2407) / 5;
    rom_set_txcap_reg(phy_param + 344, wifi > 13 ? 13 : wifi);
    int attenuation = LORA_TX_ATTENUATION - (int)(REG_READ(0x60006004) & 255) + 40;
    if (attenuation < LORA_TX_ATTENUATION) attenuation = LORA_TX_ATTENUATION;
    if (attenuation > 127) attenuation = 127;
    start_tx_tone_step(1, 0, attenuation, 0, 0, 0);
    lora_tx_tone = REG_READ(LORA_TX_TONE) & ~(1023u | LORA_TX_ENABLE);
    lora_tx_low = REG_READ(LORA_TX_TONE_LOW) & ~3u;
    REG_WRITE(LORA_TX_TONE, lora_tx_tone);
    return lora_tx_tone & LORA_TX_FINE;
}
/* Afterwards the receiver must be tuned again. */
static void lora_tx_end(void) {
    REG_WRITE(LORA_TX_TONE, lora_tx_tone);
    txcal_work_mode();
#if CONFIG_IDF_TARGET_ESP32S3
    /* The ESP32-C3 does this whenever it tunes. */
    rom_pbus_workmode();
    rom_pbus_xpd_tx_off();
    rom_pbus_xpd_rx_on(1);
    rom_set_rxclk_en(1);
#endif
}

/* One packet, starting now, with interrupts off for 3.3 ms. cfo is the carrier offset of this
 * board's crystal as lora_packet_t gives it for received packets, mirrored is as for lora_init. */
static void IRAM_ATTR lora_tx_packet(const uint8_t symbols[LORA_DATA], int32_t cfo, bool mirrored) {
    enum { UP, DOWN, QUARTER };
    /* In 1/65536 steps: 4 MHz and 812.5 kHz. 1/256 of a bin is 49.6 Hz. */
    const int32_t centre = 6710886 + cfo * 832 / 10, width = mirrored ? -1363149 : 1363149;
    static uint8_t value[LORA_PREAMBLE + 7 + LORA_DATA], kind[sizeof(value)];
    unsigned n = LORA_PREAMBLE;
    memset(value, 0, sizeof(value));
    memset(kind, UP, sizeof(kind));
    value[n++] = 8; /* sync word */
    value[n++] = 16;
    kind[n++] = DOWN;
    kind[n++] = DOWN;
    kind[n++] = QUARTER;
    value[n++] = 1;
    value[n++] = 1;
    memcpy(value + n, symbols, LORA_DATA);

    const unsigned irq = portSET_INTERRUPT_MASK_FROM_ISR();
    const uint32_t begin = esp_cpu_get_cycle_count();
    uint32_t at = 0; /* start of the symbol in 1/64 cycles */
    int32_t rest = 0;
    for (unsigned i = 0; i < sizeof(value); i++) {
        const uint32_t length = kind[i] == QUARTER ? LORA_TX_QUARTER : LORA_TX_SYMBOL;
        const uint32_t start = begin + (at >> 6), end = begin + ((at + length) >> 6);
        uint32_t now;
        while ((int32_t)((now = esp_cpu_get_cycle_count()) - end) < 0) {
            /* 2^32 is one sweep, so the chirp wraps by itself. */
            const uint32_t place = ((uint32_t)value[i] << 26) + (now - start) * LORA_TX_SLOPE;
            const int32_t f = (int32_t)((int64_t)(int32_t)(place - 0x80000000u) * width >> 32);
            const int32_t want = centre + (kind[i] == UP ? f : -f) + rest;
            const int32_t step = (want + 32768) >> 16;
            rest = want - step * 65536;
            REG_WRITE(LORA_TX_TONE_LOW, lora_tx_low | (step & 3));
            REG_WRITE(LORA_TX_TONE, lora_tx_tone | LORA_TX_ENABLE | (step >> 2 & 1023));
        }
        at += length;
    }
    REG_WRITE(LORA_TX_TONE, lora_tx_tone);
    portCLEAR_INTERRUPT_MASK_FROM_ISR(irq);
}
