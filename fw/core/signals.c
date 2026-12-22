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
    const char *id;                /* label of the SIG_FLD_ID field, 0 = none */
    uint8_t pos;
    const char *optl, *linel;      /* row labels when not Speed / Line */
    const char *optn[3];           /* names instead of numbers */
} sig_info_t;

static const sig_info_t info[SIG_NUM] = {
    [SIG_UART]    = {"UART", "bd", {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200}, 8, 3, {"TX"}, 1, 0, 1,
                     .bad = "No stop bit", .hint = "8N1, text + CR LF"},
    [SIG_I2C]     = {"I2C", "Hz", {10000, 50000, 100000}, 3, 2, {"SCL", "SDA"}, 2, I2C_SDA, 1,
                     .bad = "NACK", .hint = "write to 0x50, text"},
    [SIG_SPI]     = {"SPI", "Hz", {10000, 50000, 100000}, 3, 2, {"SCK", "MOSI", "CS"}, 3, SPI_MOSI, 1,
                     .bad = "Lost clock", .hint = "mode 0, MSB first, text"},
    [SIG_ONEWIRE] = {"1-Wire", "us slot", {70}, 1, 0, {"DQ"}, 1, 0, 0,
                     .bad = "No presence", .hint = "reset, presence, CC 44"},
    [SIG_CAN]     = {"CAN logic", "bit/s", {10000, 50000, 100000, 125000}, 4, 3, {"RXD"}, 1, 0, 1,
                     .bad = "Bad CRC", .hint = "ID 0x123, first 8 chars"},
    [SIG_DMX]     = {"DMX512", "bd", {250000}, 1, 0, {"D+"}, 1, 0, 0,
                     .bad = "Short break", .hint = "16 channels: 0,17,34..255"},
    [SIG_IR]      = {"IR remote", "", {0, 1, 2}, 3, 0, {"Receiver", "LED 38 kHz"}, 2, IR_RX, 0,
                     .bad = "Bad check", .hint = "code: address, command", .id = "Code", .optl = "Type", .optn = {"NEC", "Samsung", "RC5"}},
    [SIG_SERVO]   = {"Servo PWM", "us", {1000, 1250, 1500, 1750, 2000}, 5, 2, {"PWM"}, 1, 0, 0,
                     .bad = "2700 us", .hint = "50 Hz, pulse 1..2 ms"},
    [SIG_ECG]     = {"ECG", "bpm", {40, 60, 80, 120, 160}, 5, 1, {"Lead II"}, 1, 0, 0,
                     .bad = "Early beat", .hint = "simulated heart beat"},
    [SIG_NOISE]   = {"Noise", "S/s", {1000, 10000, 100000, 1000000}, 4, 2, {"OUT"}, 1, 0, 0,
                     .bad = "-", .hint = "random, repeats after 4096"},
    [SIG_APRS]    = {"APRS", "s", {2, 5, 10, 30}, 4, 1, {"AFSK 1200"}, 1, 0, 1,
                     .bad = "Bad FCS", .hint = "audio for a radio mic input", .id = "Call", .pos = 1, .optl = "Every"},
    [SIG_RF]      = {"RF remote", "us", {250, 320, 350, 500}, 4, 2, {"1527/2262", "HT12E"}, 2, RF_1527, 0,
                     .bad = "Bad timing", .hint = "data for a 433 MHz module", .id = "Code", .optl = "Pulse", .linel = "Type"},
    [SIG_CTCSS]   = {"CTCSS", "Hz", {0}, 50, 12, {"Tone"}, 1, 0, 0,
                     .bad = "1.5 % off", .hint = "sub-audible tone for a mic", .optl = "Tone"},
    [SIG_CUSTOM]  = {"Custom", "", {0}, 1, 0, {"OUT"}, 1, 0, 0,
                     .bad = "-", .hint = "sent from the Mac (studio)", .optl = "Source", .optn = {"from Mac"}},
    [SIG_GPS]     = {"GPS NMEA", "bd", {4800, 9600, 38400, 115200}, 4, 1, {"TX"}, 1, 0, 0,
                     .bad = "No fix", .hint = "GGA + RMC every second", .pos = 1},
};

/* EIA standard tones, tenths of a hertz */
static const uint16_t ctcss[50] = {
    670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000, 1035, 1072, 1109, 1148, 1188, 1230, 1273,
    1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899, 1928, 1966, 1995,
    2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541,
};

static int sigi(int s) { return s >= 0 && s < SIG_NUM ? s : SIG_UART; }
const char *sig_name(int s) { return s >= 0 && s < SIG_NUM ? info[s].name : "?"; }
int sig_opts(int s) { return info[sigi(s)].nopt; }
uint32_t sig_opt_value(int s, int o) {
    const sig_info_t *i = &info[sigi(s)];
    o = o >= 0 && o < i->nopt ? o : i->def_opt;
    return sigi(s) == SIG_CTCSS ? ctcss[o] : i->val[o];
}
static int add_str(char *d, int k, const char *p) { while (*p) d[k++] = *p++; d[k] = 0; return k; }
const char *sig_opt_text(int s, int o, char *b) {
    const sig_info_t *i = &info[sigi(s)];
    if (o < 0 || o >= i->nopt) o = i->def_opt;
    if (i->optn[0]) return i->optn[o];
    uint32_t v = sig_opt_value(s, o);
    int k = 0, tenths = sigi(s) == SIG_CTCSS;
    uint32_t p = 1;
    while (v / p >= 10u) p *= 10u;
    for (; p; p /= 10u) {
        if (tenths && p == 1u) b[k++] = '.';
        b[k++] = (char)('0' + v / p % 10u);
    }
    b[k++] = ' ';
    add_str(b, k, i->unit);
    return b;
}
const char *sig_opt_label(int s) { const char *l = info[sigi(s)].optl; return l ? l : "Speed"; }
const char *sig_line_label(int s) { const char *l = info[sigi(s)].linel; return l ? l : "Line"; }
int sig_lines(int s) { return info[sigi(s)].nline; }
const char *sig_line_name(int s, int l) { const sig_info_t *i = &info[sigi(s)]; return i->line[l >= 0 && l < i->nline ? l : 0]; }
int sig_has_fault(int s) { return sigi(s) != SIG_NOISE && sigi(s) != SIG_CUSTOM; }
uint32_t sig_view(const sig_cfg_t *c) {
    static const uint16_t v[SIG_NUM] = {
        [SIG_UART] = 480, [SIG_I2C] = 560, [SIG_SPI] = 480, [SIG_ONEWIRE] = 616, [SIG_CAN] = 640, [SIG_DMX] = 420,
        [SIG_NOISE] = 320, [SIG_APRS] = 440, [SIG_GPS] = 240, [SIG_CTCSS] = 0,
    };
    uint32_t n = c->sig < SIG_NUM ? v[c->sig] : 0;
    return n ? n : SIG_N_MAX;                          /* the rest: all of it */
}
const char *sig_hint(int s) { return info[sigi(s)].hint; }
const char *sig_fault_name(int s, int f) {
    return !sig_has_fault(s) ? "-" : f == SIG_F_NOISE ? "Noise" : f == SIG_F_GLITCH ? "Glitches" :
           f == SIG_F_BAD ? info[sigi(s)].bad : "None";
}

#define LAT_MAX  900000
#define LON_MAX 1800000
static const char call_set[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";
static int call_index(char ch) { for (int i = 0; call_set[i]; i++) if (call_set[i] == ch) return i; return -1; }

void sig_defaults(sig_cfg_t *c) {
    static const char msg[] = "DSO-510 TEST    ";
    c->on = 0; c->level_dv = 30; c->fault = SIG_F_NONE;
    static const char call[] = "N0CALL-7 ";
    for (int i = 0; i <= SIG_TEXT_MAX; i++) c->text[i] = msg[i];
    for (int i = 0; i <= SIG_CALL_MAX; i++) c->call[i] = call[i];
    c->lat_e4 = 522297; c->lon_e4 = 210122;            /* Warsaw */
    c->rf_code = 0x5A5A51; c->ir_code = 0x0045;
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
    for (int i = 0; i < SIG_CALL_MAX; i++) if (call_index(c->call[i]) < 0) c->call[i] = ' ';
    c->call[SIG_CALL_MAX] = 0;
    if (c->lat_e4 > LAT_MAX || c->lat_e4 < -LAT_MAX) c->lat_e4 = 0;
    if (c->lon_e4 > LON_MAX || c->lon_e4 < -LON_MAX) c->lon_e4 = 0;
    c->rf_code &= 0xFFFFFFu;
}

/* ---- fields edited character by character ---- */
int sig_has_field(int s, int f) {
    const sig_info_t *i = &info[sigi(s)];
    return f == SIG_FLD_TEXT ? i->text : f == SIG_FLD_ID ? i->id != 0 : f == SIG_FLD_POS ? i->pos : 0;
}
const char *sig_field_label(int s, int f) {
    const char *id = info[sigi(s)].id;
    return f == SIG_FLD_TEXT ? "Text" : f == SIG_FLD_ID ? (id ? id : "Code") : "Pos";
}

static int put_deg(char *b, int32_t v, int whole, char pos, char neg) {   /* "52.2297N" */
    uint32_t a = (uint32_t)(v < 0 ? -v : v), p = whole == 3 ? 1000000u : 100000u;
    int k = 0;
    for (int i = 0; i < whole + 4; i++, p /= 10u) {
        if (i == whole) b[k++] = '.';
        b[k++] = (char)('0' + a / p % 10u);
    }
    b[k++] = v < 0 ? neg : pos;
    return k;
}

static int code_digits(const sig_cfg_t *c) { return c->sig == SIG_IR ? 4 : c->line == RF_HT12 ? 3 : 6; }

int sig_field_text(const sig_cfg_t *c, int f, char *b) {
    int n = 0;
    if (!sig_has_field(c->sig, f)) { b[0] = 0; return 0; }
    if (f == SIG_FLD_TEXT) for (; n < SIG_TEXT_MAX; n++) b[n] = c->text[n];
    else if (f == SIG_FLD_POS) {
        n = put_deg(b, c->lat_e4, 2, 'N', 'S');
        b[n++] = ' ';
        n += put_deg(b + n, c->lon_e4, 3, 'E', 'W');
    } else if (c->sig == SIG_APRS) for (; n < SIG_CALL_MAX; n++) b[n] = c->call[n];
    else {
        uint32_t v = c->sig == SIG_IR ? c->ir_code : c->rf_code;
        for (int k = code_digits(c); k--; ) b[n++] = "0123456789ABCDEF"[(v >> (4 * k)) & 15u];
    }
    b[n] = 0;
    return n;
}

int sig_field_next(const sig_cfg_t *c, int f, int cur) {
    char b[SIG_FIELD_MAX + 1];
    int n = sig_field_text(c, f, b);
    if (n < 1) return 0;
    do cur = (cur + 1) % n; while (f == SIG_FLD_POS && (b[cur] == '.' || b[cur] == ' '));
    return cur;
}

static void edit_deg(int32_t *v, int whole, int cur, int d, int32_t max) {
    int len = whole + 5;                               /* digits and the point; then the hemisphere */
    if (cur == len) { *v = -*v; return; }
    if (cur == whole) return;
    int32_t p = 1, a = *v < 0 ? -*v : *v;
    for (int i = len - 1; i > cur; i--) if (i != whole) p *= 10;
    int dg = (int)(a / p % 10);
    int32_t rest = a - dg * p;
    do dg = (dg + 10 + d) % 10; while (rest + dg * p > max && dg);
    if (rest + dg * p <= max) *v = *v < 0 ? -(rest + dg * p) : rest + dg * p;
}

void sig_field_edit(sig_cfg_t *c, int f, int cur, int d) {
    char b[SIG_FIELD_MAX + 1];
    int n = sig_field_text(c, f, b);
    if (cur < 0 || cur >= n) return;
    if (f == SIG_FLD_TEXT) c->text[cur] = (char)(32 + (c->text[cur] - 32 + 95 + d) % 95);
    else if (f == SIG_FLD_POS) {
        if (cur < 8) edit_deg(&c->lat_e4, 2, cur, d, LAT_MAX);
        else if (cur > 8) edit_deg(&c->lon_e4, 3, cur - 9, d, LON_MAX);
    } else if (c->sig == SIG_APRS) {
        int m = (int)sizeof call_set - 1;
        c->call[cur] = call_set[(call_index(c->call[cur]) + m + d) % m];
    } else {
        int sh = 4 * (n - 1 - cur);
        uint32_t v = c->sig == SIG_IR ? c->ir_code : c->rf_code;
        v = (v & ~(15u << sh)) | ((((v >> sh) + 16u + (uint32_t)d) & 15u) << sh);
        if (c->sig == SIG_IR) c->ir_code = (uint16_t)v; else c->rf_code = v;
    }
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

/* ---- remote controls ---- */
/* Infrared: marks and spaces in units of half a carrier period (LED) or 4 samples per time unit (receiver). */
typedef struct { wr_t *w; int led; uint32_t per; } ir_t;   /* per: samples per time unit */
static void ir_mark(ir_t *r, uint32_t u) {
    if (!r->led) put(r->w, 0, u * r->per);
    else for (uint32_t i = 0; i < u * r->per; i++) put(r->w, !(i & 1), 1);
}
static void ir_space(ir_t *r, uint32_t u) { put(r->w, !r->led, u * r->per); }

static void mk_ir(wr_t *w, const sig_cfg_t *c, sig_plan_t *p) {
    int bad = c->fault == SIG_F_BAD, rc5 = c->opt == IR_RC5;
    uint8_t ad = (uint8_t)(c->ir_code >> 8), cm = (uint8_t)c->ir_code;
    ir_t r = {w, c->line == IR_LED, 4};
    if (r.led) {                                       /* 2 samples per carrier period: 21 or 32 periods per unit */
        r.per = rc5 ? 64 : 43;                         /* 43 / 76 kHz = 566 us */
        plan_div(p, rc5 ? 3333 : 3158);
    } else plan_div(p, rc5 ? 53340 : 33750);           /* 889 us / 4, 562.5 us / 4 */
    p->every_ms = rc5 ? 114 : 108;
    if (rc5) {                                         /* 1 1 toggle a4..a0 c5..c0; 1 = space, mark */
        uint32_t v = 3u << 12 | (uint32_t)(ad & 31) << 6 | (cm & 63);
        for (int i = 13; i >= 0; i--) {
            int b = (v >> i) & 1u;
            if (b) ir_space(&r, 1); else ir_mark(&r, 1);
            if (b != (bad && i == 2)) ir_mark(&r, 1); else ir_space(&r, 1);
        }
    } else {
        uint8_t d[4] = {ad, c->opt == IR_NEC ? (uint8_t)~ad : ad, cm, (uint8_t)~cm};
        if (bad) d[3] ^= 0x10;
        ir_mark(&r, c->opt == IR_NEC ? 16 : 8); ir_space(&r, 8);
        for (int i = 0; i < 4; i++)
            for (int k = 0; k < 8; k++) { ir_mark(&r, 1); ir_space(&r, (d[i] >> k) & 1 ? 3 : 1); }
        ir_mark(&r, 1);
    }
    ir_space(&r, 1);
}

/* Fixed-code 433 MHz remotes: the signal that keys the transmitter. 4 samples per pulse unit. */
static void mk_rf(wr_t *w, const sig_cfg_t *c) {
    const uint32_t u = 4;
    int bad = c->fault == SIG_F_BAD;
    if (c->line == RF_HT12) {                          /* pilot, start pulse, 12 bits: 1 = low 2 high 1, 0 = low 1 high 2 */
        put(w, 0, 36 * u); put(w, 1, u);
        for (int i = 11; i >= 0; i--) {
            uint32_t lo = (c->rf_code >> i) & 1 ? 2 : 1;
            put(w, 0, lo * u); put(w, 1, (3 - lo) * u + (bad && i == 5 ? 2 * u : 0));
        }
    } else {                                           /* EV1527, PT2262: 24 bits, then sync 1 : 31 */
        for (int i = 23; i >= 0; i--) {
            uint32_t hi = (c->rf_code >> i) & 1 ? 3 : 1;
            if (bad && i == 11) hi = 2;
            put(w, 1, hi * u); put(w, 0, (4 - hi) * u);
        }
        put(w, 1, u); put(w, 0, 31 * u);
    }
}

/* ---- GPS: one second of NMEA ---- */
typedef struct { char *b; int n; } str_t;
static void st(str_t *s, const char *p) { while (*p) s->b[s->n++] = *p++; }
static void num(str_t *s, uint32_t v, int digits) { for (int k = digits; k--; v /= 10u) s->b[s->n + k] = (char)('0' + v % 10u); s->n += digits; }
static void nmea_pos(str_t *s, const sig_cfg_t *c) {   /* ddmm.mmmm,N,dddmm.mmmm,E */
    for (int i = 0; i < 2; i++) {
        int32_t v = i ? c->lon_e4 : c->lat_e4;
        uint32_t a = (uint32_t)(v < 0 ? -v : v), m = a % 10000u * 60u;
        num(s, a / 10000u, i ? 3 : 2); num(s, m / 10000u, 2); st(s, "."); num(s, m % 10000u, 4);
        st(s, i ? (v < 0 ? ",W" : ",E") : (v < 0 ? ",S," : ",N,"));
    }
}
static void nmea_end(str_t *s, int from) {
    uint8_t x = 0;
    for (int i = from + 1; i < s->n; i++) x ^= (uint8_t)s->b[i];
    st(s, "*");
    s->b[s->n++] = "0123456789ABCDEF"[x >> 4]; s->b[s->n++] = "0123456789ABCDEF"[x & 15];
    st(s, "\r\n");
}
static void mk_gps(wr_t *w, const sig_cfg_t *c, uint32_t seq) {
    char b[200];
    str_t s = {b, 0};
    int fix = c->fault != SIG_F_BAD;
    uint32_t t = (12u * 3600u + seq) % 86400u;
    for (int k = 0; k < 2; k++) {
        int from = s.n;
        st(&s, k ? "$GPRMC," : "$GPGGA,");
        num(&s, t / 3600u, 2); num(&s, t / 60u % 60u, 2); num(&s, t % 60u, 2); st(&s, ".00,");
        if (k) st(&s, fix ? "A," : "V,");
        if (fix) nmea_pos(&s, c); else st(&s, ",,,");
        if (k) st(&s, fix ? ",0.0,0.0,010127,,,A" : ",,,010127,,,N");
        else st(&s, fix ? ",1,08,1.0,100.0,M,35.0,M,," : ",0,00,99.9,,,,,,");
        nmea_end(&s, from);
    }
    put(w, 1, 8);
    for (int i = 0; i < s.n; i++) uart_char(w, (uint8_t)b[i], 4, 1, 1);
    put(w, 1, 8);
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

/* APRS position report: AX.25 UI frame, NRZI, Bell 202 tones 1200 / 2200 Hz. 13200 samples/s, 11 per bit. */
#define AFSK_HZ 13200u
typedef struct { wr_t *w; uint32_t ph; int tone, ones; uint16_t crc; } afsk_t;
static float sin01(float x) {                          /* 0.5 + 0.5 sin(2 pi x), x in [0, 1) */
    if (x >= 0.75f) x -= 1.0f;
    if (x > 0.25f) x = 0.5f - x;
    float a = x * 6.2831853f, q = a * a;
    return 0.5f + 0.5f * a * (1.0f - q / 6.0f * (1.0f - q / 20.0f * (1.0f - q / 42.0f)));
}
static void afsk_bit(afsk_t *a, int b) {
    if (!b) a->tone ^= 1;                              /* NRZI: 0 changes the tone */
    for (int i = 0; i < 11; i++) {
        if (a->w->n >= a->w->max) { a->w->over = 1; return; }
        a->w->out[a->w->n++] = (uint16_t)(sin01((float)a->ph / 66.0f) * (float)a->w->hi + 0.5f);
        a->ph = (a->ph + (a->tone ? 11u : 6u)) % 66u;  /* 2200 / 13200 = 11 / 66, 1200 / 13200 = 6 / 66 */
    }
}
static void ax_flag(afsk_t *a) { for (int i = 0; i < 8; i++) afsk_bit(a, (0x7E >> i) & 1); a->ones = 0; }
static void ax_byte(afsk_t *a, uint8_t v, int fcs) {
    for (int i = 0; i < 8; i++) {
        int b = (v >> i) & 1;
        if (fcs) a->crc = (uint16_t)((a->crc >> 1) ^ ((a->crc ^ b) & 1 ? 0x8408 : 0));
        afsk_bit(a, b);
        if (!b) a->ones = 0;
        else if (++a->ones == 5) { afsk_bit(a, 0); a->ones = 0; }
    }
}
static void ax_addr(afsk_t *a, const char *call, uint8_t base) {   /* "SP5ABC-7 " */
    int i = 0, k = 0, ssid = 0;
    while (call[i] == ' ') i++;
    for (; k < 6; k++) {
        char ch = call[i] && call[i] != '-' && call[i] != ' ' ? call[i++] : ' ';
        ax_byte(a, (uint8_t)(ch << 1), 1);
    }
    while (call[i] && call[i] != '-') i++;
    if (call[i] == '-') for (i++; call[i] >= '0' && call[i] <= '9'; i++) ssid = ssid * 10 + call[i] - '0';
    ax_byte(a, (uint8_t)(base | (ssid & 15) << 1), 1);
}
static void mk_aprs(wr_t *w, const sig_cfg_t *c) {
    afsk_t a = {w, 0, 0, 0, 0xFFFF};
    char b[48];
    str_t s = {b, 0};
    st(&s, "!");
    for (int i = 0; i < 2; i++) {                      /* ddmm.mmN/dddmm.mmE */
        int32_t v = i ? c->lon_e4 : c->lat_e4;
        uint32_t d = (uint32_t)(v < 0 ? -v : v), m = (d % 10000u * 60u + 50u) / 100u;
        num(&s, d / 10000u, i ? 3 : 2); num(&s, m / 100u, 2); st(&s, "."); num(&s, m % 100u, 2);
        st(&s, i ? (v < 0 ? "W[" : "E[") : (v < 0 ? "S/" : "N/"));
    }
    int n = text_len(c);
    for (int i = 0; i < n; i++) b[s.n++] = c->text[i];
    for (int i = 0; i < 24; i++) ax_flag(&a);          /* 160 ms */
    ax_addr(&a, "APZ510", 0xE0);                       /* experimental software; sent direct, not for repeating */
    ax_addr(&a, c->call, 0x61);
    ax_byte(&a, 0x03, 1); ax_byte(&a, 0xF0, 1);
    for (int i = 0; i < s.n; i++) ax_byte(&a, (uint8_t)b[i], 1);
    uint16_t f = (uint16_t)~a.crc;
    if (c->fault == SIG_F_BAD) f ^= 0x0100;
    ax_byte(&a, (uint8_t)f, 0); ax_byte(&a, (uint8_t)(f >> 8), 0);
    ax_flag(&a); ax_flag(&a);
    if (w->n < w->max) w->out[w->n++] = w->hi / 2; else w->over = 1;   /* rest level until the next packet */
}

/* CTCSS: a whole number of periods (two) at a rate the timer hits almost exactly */
static void mk_ctcss(wr_t *w, const sig_cfg_t *c, sig_plan_t *p) {
    uint32_t f10 = sig_opt_value(SIG_CTCSS, c->opt);
    if (c->fault == SIG_F_BAD) f10 = f10 * 1015u / 1000u;
    uint32_t best = 0, bdiv = 0;
    uint64_t berr = ~0ull;
    for (uint32_t n = 400; n <= 1000; n++) {           /* samples per period */
        uint64_t den = (uint64_t)f10 * n, num = (uint64_t)GEN_TIMER_HZ * 10u;
        uint32_t div = (uint32_t)((num + den / 2u) / den);
        if (div < GEN_MIN_DIV) continue;
        uint64_t got = (uint64_t)div * den, err = got > num ? got - num : num - got;
        if (err < berr) { berr = err; best = n; bdiv = div; }
    }
    if (2u * best > w->max) { w->over = 1; return; }
    for (uint32_t i = 0; i < 2u * best; i++)
        w->out[w->n++] = (uint16_t)(sin01((float)(i % best) / (float)best) * (float)w->hi + 0.5f);
    plan_div(p, bdiv);
}

#define NOISE_N 4096u
static uint32_t rnd(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }

static void mk_noise(wr_t *w) {                        /* sum of three: roughly bell shaped */
    uint32_t s = 0x1234567u;
    if (w->max < NOISE_N) { w->over = 1; return; }
    while (w->n < NOISE_N) {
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

uint32_t sig_build(const sig_cfg_t *cfg, uint32_t seq, uint16_t *out, uint32_t max, sig_plan_t *p) {
    sig_cfg_t c = *cfg;
    sig_clamp(&c);
    wr_t w = {out, 0, max < 65535u ? max : 65535u, gen_code_mv(c.level_dv * 100), 0};
    uint32_t v = sig_opt_value(c.sig, c.opt);
    p->every_ms = 0;
    switch (c.sig) {
    case SIG_I2C:     mk_i2c(&w, &c);     plan_rate(p, v * SPB); break;
    case SIG_SPI:     mk_spi(&w, &c);     plan_rate(p, v * SPB); break;
    case SIG_ONEWIRE: mk_onewire(&w, &c); plan_div(p, 1200); break;       /* 5 us */
    case SIG_CAN:     mk_can(&w, &c);     plan_rate(p, v * SPB); break;
    case SIG_DMX:     mk_dmx(&w, &c);     plan_div(p, 240); break;        /* 1 us */
    case SIG_IR:      mk_ir(&w, &c, p);   break;
    case SIG_RF:      mk_rf(&w, &c);      plan_div(p, v * 60u); break;    /* a quarter of the pulse unit */
    case SIG_APRS:    mk_aprs(&w, &c);    plan_rate(p, AFSK_HZ); p->every_ms = (uint16_t)(v * 1000u); break;
    case SIG_CTCSS:   mk_ctcss(&w, &c, p); break;
    case SIG_CUSTOM:  w.over = 1; break;        /* not rendered here: the table comes from the computer */
    case SIG_GPS:     mk_gps(&w, &c, seq); plan_rate(p, v * 4u); p->every_ms = 1000; break;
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

/* "SIG2", the fields in order, two spare bytes, CRC-16 (low byte first) */
#define OFF_CRC (SIG_BLOCK_LEN - 2u)
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

void sig_pack(uint8_t *o, const sig_cfg_t *c) {
    for (uint32_t i = 0; i < SIG_BLOCK_LEN; i++) o[i] = 0;
    o[0] = 'S'; o[1] = 'I'; o[2] = 'G'; o[3] = '2';
    o[4] = c->on; o[5] = c->sig; o[6] = c->opt; o[7] = c->line; o[8] = c->level_dv; o[9] = c->fault;
    for (int i = 0; i < SIG_TEXT_MAX; i++) o[10 + i] = (uint8_t)c->text[i];
    for (int i = 0; i < SIG_CALL_MAX; i++) o[26 + i] = (uint8_t)c->call[i];
    put32(o + 35, (uint32_t)c->lat_e4); put32(o + 39, (uint32_t)c->lon_e4);
    o[43] = (uint8_t)c->rf_code; o[44] = (uint8_t)(c->rf_code >> 8); o[45] = (uint8_t)(c->rf_code >> 16);
    o[46] = (uint8_t)c->ir_code; o[47] = (uint8_t)(c->ir_code >> 8);
    uint16_t crc = sp_crc16(0xFFFF, o, OFF_CRC);
    o[OFF_CRC] = (uint8_t)crc; o[OFF_CRC + 1] = (uint8_t)(crc >> 8);
}

int sig_unpack(const uint8_t *in, sig_cfg_t *c) {
    if (in[0] != 'S' || in[1] != 'I' || in[2] != 'G' || in[3] != '2') return 0;
    if ((uint16_t)(in[OFF_CRC] | (in[OFF_CRC + 1] << 8)) != sp_crc16(0xFFFF, in, OFF_CRC)) return 0;
    c->on = in[4]; c->sig = in[5]; c->opt = in[6]; c->line = in[7]; c->level_dv = in[8]; c->fault = in[9];
    for (int i = 0; i < SIG_TEXT_MAX; i++) c->text[i] = (char)in[10 + i];
    for (int i = 0; i < SIG_CALL_MAX; i++) c->call[i] = (char)in[26 + i];
    c->lat_e4 = (int32_t)get32(in + 35); c->lon_e4 = (int32_t)get32(in + 39);
    c->rf_code = get32(in + 43) & 0xFFFFFFu; c->ir_code = (uint16_t)(in[46] | in[47] << 8);
    sig_clamp(c);
    return 1;
}
