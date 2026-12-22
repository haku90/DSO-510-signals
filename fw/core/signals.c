#include "signals.h"
#include "gen.h"
#include "stream_proto.h"

typedef struct {
    const char *name, *unit;
    uint32_t val[8];
    uint8_t nopt, def_opt;
    const char *line[3];
    uint8_t nline, def_line, text;
    const char *bad, *hint;
} sig_info_t;

static const sig_info_t info[SIG_NUM] = {
    [SIG_UART]    = {"UART", "bd", {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200}, 8, 3, {"TX"}, 1, 0, 1,
                     "No stop bit", "8N1, text + CR LF"},
    [SIG_I2C]     = {"I2C", "Hz", {10000, 50000, 100000}, 3, 2, {"SCL", "SDA"}, 2, I2C_SDA, 1,
                     "NACK", "write to 0x50, text"},
    [SIG_SPI]     = {"SPI", "Hz", {10000, 50000, 100000}, 3, 2, {"SCK", "MOSI", "CS"}, 3, SPI_MOSI, 1,
                     "Lost clock", "mode 0, MSB first, text"},
    [SIG_ONEWIRE] = {"1-Wire", "us slot", {70}, 1, 0, {"DQ"}, 1, 0, 0,
                     "No presence", "reset, presence, CC 44"},
    [SIG_CAN]     = {"CAN logic", "bit/s", {10000, 50000, 100000, 125000}, 4, 3, {"RXD"}, 1, 0, 1,
                     "Bad CRC", "ID 0x123, first 8 chars"},
    [SIG_DMX]     = {"DMX512", "bd", {250000}, 1, 0, {"D+"}, 1, 0, 0,
                     "Short break", "16 channels: 0,17,34..255"},
    [SIG_IR]      = {"IR NEC", "ms", {108}, 1, 0, {"OUT"}, 1, 0, 0,
                     "Bad check", "receiver out, addr 00 cmd 45"},
    [SIG_SERVO]   = {"Servo PWM", "us", {1000, 1250, 1500, 1750, 2000}, 5, 2, {"PWM"}, 1, 0, 0,
                     "2700 us", "50 Hz, pulse 1..2 ms"},
    [SIG_ECG]     = {"ECG", "bpm", {40, 60, 80, 120, 160}, 5, 1, {"Lead II"}, 1, 0, 0,
                     "Early beat", "simulated heart beat"},
    [SIG_NOISE]   = {"Noise", "S/s", {1000, 10000, 100000, 1000000}, 4, 2, {"OUT"}, 1, 0, 0,
                     "-", "random, repeats after 4096"},
};

static int sigi(int s) { return s >= 0 && s < SIG_NUM ? s : SIG_UART; }
const char *sig_name(int s) { return s >= 0 && s < SIG_NUM ? info[s].name : "?"; }
int sig_opts(int s) { return info[sigi(s)].nopt; }
uint32_t sig_opt_value(int s, int o) { const sig_info_t *i = &info[sigi(s)]; return i->val[o >= 0 && o < i->nopt ? o : i->def_opt]; }
const char *sig_opt_unit(int s) { return info[sigi(s)].unit; }
int sig_lines(int s) { return info[sigi(s)].nline; }
const char *sig_line_name(int s, int l) { const sig_info_t *i = &info[sigi(s)]; return i->line[l >= 0 && l < i->nline ? l : 0]; }
int sig_has_text(int s) { return info[sigi(s)].text; }
int sig_has_fault(int s) { return sigi(s) != SIG_NOISE; }
const char *sig_hint(int s) { return info[sigi(s)].hint; }
const char *sig_fault_name(int s, int f) {
    return !sig_has_fault(s) ? "-" : f == SIG_F_NOISE ? "Noise" : f == SIG_F_GLITCH ? "Glitches" :
           f == SIG_F_BAD ? info[sigi(s)].bad : "None";
}

void sig_defaults(sig_cfg_t *c) {
    static const char msg[] = "DSO-510 TEST    ";
    c->on = 0; c->level_dv = 30; c->fault = SIG_F_NONE;
    for (int i = 0; i <= SIG_TEXT_MAX; i++) c->text[i] = msg[i];
    sig_select(c, SIG_UART);
}

void sig_select(sig_cfg_t *c, int s) {
    c->sig = (uint8_t)sigi(s);
    c->opt = info[c->sig].def_opt;
    c->line = info[c->sig].def_line;
}

void sig_clamp(sig_cfg_t *c) {
    c->on = c->on ? 1 : 0;
    if (c->sig >= SIG_NUM) sig_select(c, SIG_UART);
    if (c->opt >= info[c->sig].nopt) c->opt = info[c->sig].def_opt;
    if (c->line >= info[c->sig].nline) c->line = info[c->sig].def_line;
    if (c->level_dv < SIG_LEVEL_MIN) c->level_dv = SIG_LEVEL_MIN;
    if (c->level_dv > SIG_LEVEL_MAX) c->level_dv = SIG_LEVEL_MAX;
    if (c->fault >= SIG_F_NUM) c->fault = SIG_F_NONE;
    for (int i = 0; i < SIG_TEXT_MAX; i++) if (c->text[i] < 32 || c->text[i] > 126) c->text[i] = ' ';
    c->text[SIG_TEXT_MAX] = 0;
}

/* ---- table writer ---- */
typedef struct { uint16_t *out; uint32_t n, max; uint16_t hi; int over; } wr_t;

static void put(wr_t *w, int level, uint32_t count) {
    while (count--) {
        if (w->n >= w->max) { w->over = 1; return; }
        w->out[w->n++] = level ? w->hi : 0;
    }
}

/* total timer divider -> prescaler and reload */
static void plan_div(sig_plan_t *p, uint32_t div) {
    if (div < GEN_MIN_DIV) div = GEN_MIN_DIV;
    uint32_t ps = (div + 65535u) / 65536u;
    p->psc = (uint16_t)(ps - 1u);
    p->arr = (uint16_t)((div + ps / 2u) / ps - 1u);
}
static void plan_rate(sig_plan_t *p, uint32_t rate) { plan_div(p, (GEN_TIMER_HZ + rate / 2u) / rate); }

static int text_len(const sig_cfg_t *c) {              /* without trailing spaces, at least 1 */
    int n = SIG_TEXT_MAX;
    while (n > 1 && c->text[n - 1] == ' ') n--;
    return n;
}

/* ---- digital signals ---- */
#define SPB 8u      /* samples per bit */

static void uart_char(wr_t *w, uint8_t b, uint32_t spb, int stops, int good_stop) {
    put(w, 0, spb);
    for (int i = 0; i < 8; i++) put(w, (b >> i) & 1, spb);
    put(w, good_stop, spb * (uint32_t)stops);
}

static void mk_uart(wr_t *w, const sig_cfg_t *c) {
    int n = text_len(c), bad = c->fault == SIG_F_BAD;
    put(w, 1, 10 * SPB);
    for (int i = 0; i < n; i++) uart_char(w, (uint8_t)c->text[i], SPB, 1, !(bad && i == n - 1));
    if (bad) put(w, 1, 2 * SPB);
    uart_char(w, '\r', SPB, 1, 1);
    uart_char(w, '\n', SPB, 1, 1);
    put(w, 1, 10 * SPB);
}

/* one I2C bit time: SCL low 2, high 4, low 2; SDA steady */
static void i2c_bit(wr_t *w, int line, int b) {
    if (line == I2C_SDA) put(w, b, 8);
    else { put(w, 0, 2); put(w, 1, 4); put(w, 0, 2); }
}
static void i2c_byte(wr_t *w, int line, uint8_t b, int nack) {
    for (int i = 7; i >= 0; i--) i2c_bit(w, line, (b >> i) & 1);
    i2c_bit(w, line, nack);
}
static void mk_i2c(wr_t *w, const sig_cfg_t *c) {
    int l = c->line, n = text_len(c), nack = c->fault == SIG_F_BAD;
    put(w, 1, 10 * SPB);
    if (l == I2C_SDA) { put(w, 1, 4); put(w, 0, 4); } else { put(w, 1, 6); put(w, 0, 2); }    /* START */
    i2c_byte(w, l, 0x50 << 1, nack);
    if (!nack) for (int i = 0; i < n; i++) i2c_byte(w, l, (uint8_t)c->text[i], 0);
    if (l == I2C_SDA) { put(w, 0, 4); put(w, 1, 4); } else { put(w, 0, 2); put(w, 1, 6); }    /* STOP */
    put(w, 1, 10 * SPB);
}

static void mk_spi(wr_t *w, const sig_cfg_t *c) {
    int l = c->line, n = text_len(c), idle = l == SPI_CS;
    put(w, idle, 10 * SPB);
    put(w, 0, SPB);                                    /* CS low one bit before the first clock */
    for (int i = 0; i < n; i++) {
        for (int k = 7; k >= 0; k--) {
            int lost = c->fault == SIG_F_BAD && i == n - 1 && k == 3;
            if (l == SPI_SCK) { put(w, 0, 4); put(w, !lost, 4); }
            else put(w, l == SPI_MOSI ? ((uint8_t)c->text[i] >> k) & 1 : 0, SPB);
        }
    }
    put(w, 0, SPB);
    put(w, idle, 10 * SPB);
}

/* 5 us samples */
static void mk_onewire(wr_t *w, const sig_cfg_t *c) {
    static const uint8_t cmd[2] = {0xCC, 0x44};        /* skip ROM, convert T */
    int present = c->fault != SIG_F_BAD;
    put(w, 1, 100);
    put(w, 0, 96); put(w, 1, 6); put(w, !present, 24); put(w, 1, 66);
    for (int i = 0; i < 2; i++)
        for (int k = 0; k < 8; k++) {
            if ((cmd[i] >> k) & 1) { put(w, 0, 1); put(w, 1, 13); }
            else { put(w, 0, 12); put(w, 1, 2); }
        }
    put(w, 1, 100);
}

/* Classic CAN data frame as a transceiver's RXD pin shows it: dominant = 0 V, recessive = high. */
typedef struct { wr_t *w; int last, run; uint16_t crc; } can_t;
static void can_raw(can_t *k, int b) {                 /* with bit stuffing */
    put(k->w, b, SPB);
    if (b == k->last) k->run++; else { k->last = b; k->run = 1; }
    if (k->run == 5) { put(k->w, !b, SPB); k->last = !b; k->run = 1; }
}
static void can_bits(can_t *k, uint32_t v, int n) {
    while (n--) {
        int b = (v >> n) & 1u, x = b ^ ((k->crc >> 14) & 1);
        k->crc = (uint16_t)((k->crc << 1) & 0x7FFF);
        if (x) k->crc ^= 0x4599;
        can_raw(k, b);
    }
}
static void mk_can(wr_t *w, const sig_cfg_t *c) {
    can_t k = {w, 1, 0, 0};
    int n = text_len(c);
    if (n > 8) n = 8;
    put(w, 1, 11 * SPB);
    can_bits(&k, 0, 1);                                /* SOF */
    can_bits(&k, 0x123, 11);
    can_bits(&k, 0, 3);                                /* RTR, IDE, r0 */
    can_bits(&k, (uint32_t)n, 4);
    for (int i = 0; i < n; i++) can_bits(&k, (uint8_t)c->text[i], 8);
    uint16_t crc = k.crc;
    if (c->fault == SIG_F_BAD) crc ^= 0x0010;
    for (int i = 14; i >= 0; i--) can_raw(&k, (crc >> i) & 1);
    put(w, 1, SPB); put(w, 0, SPB);                    /* CRC delimiter, ACK from another node */
    put(w, 1, (1 + 7 + 3) * SPB);                      /* ACK delimiter, end of frame, interframe space */
}

/* 1 us samples, 4 per bit */
static void mk_dmx(wr_t *w, const sig_cfg_t *c) {
    put(w, 1, 100);
    put(w, 0, c->fault == SIG_F_BAD ? 48 : 100);       /* break: at least 88 us */
    put(w, 1, 12);
    uart_char(w, 0, 4, 2, 1);                          /* start code */
    for (int i = 0; i < 16; i++) uart_char(w, (uint8_t)(i * 17), 4, 2, 1);
}

/* NEC remote control as a demodulating receiver outputs it (active low); 4 samples per 562.5 us */
static void mk_ir(wr_t *w, const sig_cfg_t *c) {
    uint8_t d[4] = {0x00, 0xFF, 0x45, 0xBA};
    if (c->fault == SIG_F_BAD) d[3] ^= 0x10;
    put(w, 0, 16 * 4); put(w, 1, 8 * 4);
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 8; k++) { put(w, 0, 4); put(w, 1, (d[i] >> k) & 1 ? 12 : 4); }
    put(w, 0, 4);
    if (w->n < 192u * 4u) put(w, 1, 192u * 4u - w->n);  /* 108 ms frame period */
}

/* ---- analogue signals ---- */
static float expn(float x) {                           /* e^-x, x >= 0 */
    float r = 1.0f / (1.0f + x / 256.0f);
    for (int i = 0; i < 8; i++) r *= r;
    return r;
}
static float bump(float t, float at, float width) { float u = (t - at) / width; u *= u; return u > 40.0f ? 0.0f : expn(u * 0.5f); }

/* one beat at time t from its R peak; k squeezes the P and T waves towards it at high rates */
static float beat(float t, float k, int early) {
    if (early) return 0.75f * bump(t, 0.0f, 0.035f) - 0.22f * bump(t, 0.13f * k, 0.05f);
    return 0.10f * bump(t, -0.17f * k, 0.022f) - 0.08f * bump(t, -0.028f, 0.009f) + 0.75f * bump(t, 0.0f, 0.010f)
         - 0.16f * bump(t, 0.028f, 0.009f) + 0.20f * bump(t, 0.27f * k, 0.045f * k);
}

#define ECG_HZ 500u
static void mk_ecg(wr_t *w, const sig_cfg_t *c) {      /* four beats */
    uint32_t rr = ECG_HZ * 60u / sig_opt_value(SIG_ECG, c->opt), n = 4 * rr;
    float len = (float)n / ECG_HZ, step = (float)rr / ECG_HZ, k = step < 0.7f ? step / 0.7f : 1.0f;
    if (n > w->max) { w->over = 1; return; }
    for (uint32_t i = 0; i < n; i++) {
        float t = (float)i / ECG_HZ, v = 0.25f;
        for (int b = 0; b < 4; b++) {
            int early = c->fault == SIG_F_BAD && b == 2;
            float d = t - step * ((float)b + (early ? 0.15f : 0.5f));
            if (d > len / 2) d -= len;                 /* the table is a loop */
            if (d < -len / 2) d += len;
            v += beat(d, k, early);
        }
        v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
        w->out[w->n++] = (uint16_t)(v * (float)w->hi + 0.5f);
    }
}

static uint32_t rnd(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }

static void mk_noise(wr_t *w) {                        /* sum of three: roughly bell shaped */
    uint32_t s = 0x1234567u;
    if (w->max < SIG_N_MAX) { w->over = 1; return; }
    while (w->n < SIG_N_MAX) {
        uint32_t a = (rnd(&s) >> 20) + (rnd(&s) >> 20) + (rnd(&s) >> 20);
        w->out[w->n++] = (uint16_t)(a * w->hi / (3u * 4095u));
    }
}

/* ---- faults that apply to every signal ---- */
static void add_noise(wr_t *w) {                       /* +-6 % of the high level */
    uint32_t s = 0xBEEF123u;
    int amp = w->hi * 6 / 100;
    for (uint32_t i = 0; i < w->n; i++) {
        int v = w->out[i] + (int)(rnd(&s) % (uint32_t)(2 * amp + 1)) - amp;
        w->out[i] = (uint16_t)(v < 0 ? 0 : v > 4095 ? 4095 : v);
    }
}
static void add_glitches(wr_t *w) {                    /* single inverted samples */
    for (uint32_t i = 105; i < w->n; i += 211) w->out[i] = w->out[i] > w->hi / 2 ? 0 : w->hi;
}

uint32_t sig_build(const sig_cfg_t *cfg, uint16_t *out, uint32_t max, sig_plan_t *p) {
    sig_cfg_t c = *cfg;
    sig_clamp(&c);
    wr_t w = {out, 0, max < 65535u ? max : 65535u, gen_code_mv(c.level_dv * 100), 0};
    uint32_t v = sig_opt_value(c.sig, c.opt);
    switch (c.sig) {
    case SIG_I2C:     mk_i2c(&w, &c);     plan_rate(p, v * SPB); break;
    case SIG_SPI:     mk_spi(&w, &c);     plan_rate(p, v * SPB); break;
    case SIG_ONEWIRE: mk_onewire(&w, &c); plan_div(p, 1200); break;       /* 5 us */
    case SIG_CAN:     mk_can(&w, &c);     plan_rate(p, v * SPB); break;
    case SIG_DMX:     mk_dmx(&w, &c);     plan_div(p, 240); break;        /* 1 us */
    case SIG_IR:      mk_ir(&w, &c);      plan_div(p, 33750); break;      /* 562.5 us / 4 */
    case SIG_SERVO: {                                                     /* 10 us, 20 ms period */
        uint32_t us = c.fault == SIG_F_BAD ? 2700u : v;
        put(&w, 1, us / 10u); put(&w, 0, 2000u - us / 10u);
        plan_div(p, 2400); break;
    }
    case SIG_ECG:     mk_ecg(&w, &c);     plan_rate(p, ECG_HZ); break;
    case SIG_NOISE:   mk_noise(&w);       plan_rate(p, v); break;
    default:          mk_uart(&w, &c);    plan_rate(p, v * SPB); break;
    }
    if (w.over) { p->n = 0; return 0; }
    if (sig_has_fault(c.sig)) {
        if (c.fault == SIG_F_NOISE) add_noise(&w);
        if (c.fault == SIG_F_GLITCH) add_glitches(&w);
    }
    p->n = (uint16_t)w.n;
    return w.n;
}

/* "SIG1", six fields, text, CRC-16 (low byte first) */
void sig_pack(uint8_t *o, const sig_cfg_t *c) {
    o[0] = 'S'; o[1] = 'I'; o[2] = 'G'; o[3] = '1';
    o[4] = c->on; o[5] = c->sig; o[6] = c->opt; o[7] = c->line; o[8] = c->level_dv; o[9] = c->fault;
    for (int i = 0; i < SIG_TEXT_MAX; i++) o[10 + i] = (uint8_t)c->text[i];
    uint16_t crc = sp_crc16(0xFFFF, o, 26);
    o[26] = (uint8_t)crc; o[27] = (uint8_t)(crc >> 8);
}

int sig_unpack(const uint8_t *in, sig_cfg_t *c) {
    if (in[0] != 'S' || in[1] != 'I' || in[2] != 'G' || in[3] != '1') return 0;
    if ((uint16_t)(in[26] | (in[27] << 8)) != sp_crc16(0xFFFF, in, 26)) return 0;
    c->on = in[4]; c->sig = in[5]; c->opt = in[6]; c->line = in[7]; c->level_dv = in[8]; c->fault = in[9];
    for (int i = 0; i < SIG_TEXT_MAX; i++) c->text[i] = (char)in[10 + i];
    sig_clamp(c);
    return 1;
}
