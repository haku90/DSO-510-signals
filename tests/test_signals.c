/* The protocol signals are read back by decoders written independently of the encoder: each works on the sample
   table and its real playing rate, as a logic analyser would. */
#include "test.h"
#include "signals.h"
#include "control.h"
#include <stdint.h>
#include <stdlib.h>

static uint16_t tab[SIG_N_MAX], tab2[SIG_N_MAX];
static sig_plan_t P;
static uint32_t N;

static double rate(void) { return 240e6 / ((double)(P.psc + 1) * (P.arr + 1)); }
static int hi_at(double us) {                          /* logic level at a time, table looped */
    long i = (long)floor(us * 1e-6 * rate());
    return tab[((i % (long)N) + (long)N) % (long)N] > 1500;
}
static void build(sig_cfg_t *c) { N = sig_build(c, tab, SIG_N_MAX, &P); CHECK(N > 0); CHECK_EQ(N, P.n);
                                  CHECK((P.psc + 1.0) * (P.arr + 1.0) >= 240.0); }
static double len_us(void) { return N / rate() * 1e6; }
static double next_edge(double t, int level) {         /* first time >= t at which the line is at level */
    double st = 1e6 / rate();
    for (double u = t; u < t + 2 * len_us(); u += st) if (hi_at(u) == level) return u;
    return -1;
}

/* returns characters decoded, counts framing errors */
static int uart_decode(double baud, double t, uint8_t *out, int max, int *ferr) {
    double bit = 1e6 / baud, end = len_us();
    int n = 0; *ferr = 0;
    while (n < max) {
        while (t < end && hi_at(t)) t += 0.5e6 / rate();
        if (t >= end) break;
        uint8_t b = 0;
        for (int i = 0; i < 8; i++) b |= (uint8_t)(hi_at(t + (1.5 + i) * bit) << i);
        if (!hi_at(t + 9.5 * bit)) (*ferr)++;
        out[n++] = b;
        t += 9.5 * bit;
        while (t < end && !hi_at(t)) t += 0.5e6 / rate();
    }
    return n;
}

static void t_uart(void) {
    static const uint32_t bd[] = {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200};
    sig_cfg_t c; uint8_t b[40]; int fe;
    sig_defaults(&c);
    CHECK_EQ(sig_opts(SIG_UART), 8);
    for (int i = 0; i < 8; i++) {
        c.opt = (uint8_t)i; build(&c);
        CHECK_EQ(sig_opt_value(SIG_UART, i), bd[i]);
        CHECK(fabs(rate() / 8 / bd[i] - 1) < 0.005);
        int n = uart_decode(bd[i], 0, b, 40, &fe);
        CHECK_EQ(n, 14); CHECK_EQ(fe, 0); CHECK(memcmp(b, "DSO-510 TEST\r\n", 14) == 0);
    }
    c.fault = SIG_F_BAD; build(&c);
    CHECK_EQ(uart_decode(115200, 0, b, 40, &fe), 14); CHECK_EQ(fe, 1);
    c.fault = SIG_F_NOISE; build(&c);                  /* noise stays clear of the logic threshold */
    CHECK_EQ(uart_decode(115200, 0, b, 40, &fe), 14); CHECK_EQ(fe, 0); CHECK(memcmp(b, "DSO-510 TEST\r\n", 14) == 0);
    memset(c.text, '~', 16); c.fault = 0; build(&c);
    CHECK_EQ(uart_decode(115200, 0, b, 40, &fe), 18);
    memset(c.text, ' ', 16); build(&c);
    CHECK_EQ(uart_decode(115200, 0, b, 40, &fe), 3); CHECK_EQ(b[0], ' ');
}

/* I2C from both wires: START / STOP conditions, bits sampled on rising SCL */
static int i2c_decode(const uint16_t *scl, const uint16_t *sda, uint32_t n, uint8_t *out, int *acks, int *starts, int *stops, int *viol) {
    int bits = 0, cnt = 0, v = 0, on = 0; *acks = *starts = *stops = *viol = 0;
    for (uint32_t i = 1; i < n; i++) {
        int c0 = scl[i - 1] > 1500, c1 = scl[i] > 1500, d0 = sda[i - 1] > 1500, d1 = sda[i] > 1500;
        if (c0 && c1 && d0 != d1) {
            if (!d1) { (*starts)++; on = 1; bits = 0; v = 0; }
            else { (*stops)++; if (bits > 1) (*viol)++; on = 0; }
        }
        if (on && !c0 && c1) {
            if (bits < 8) { v = v << 1 | d1; bits++; }
            else { out[cnt++] = (uint8_t)v; if (!d1) (*acks)++; bits = 0; v = 0; }
        }
    }
    return cnt;
}
static void t_i2c(void) {
    sig_cfg_t c; uint8_t b[40]; int a, s, p, v;
    sig_defaults(&c); sig_select(&c, SIG_I2C);
    CHECK_EQ(c.line, I2C_SDA);
    for (int bad = 0; bad < 2; bad++) {
        c.fault = bad ? SIG_F_BAD : 0;
        c.line = I2C_SCL; build(&c); memcpy(tab2, tab, sizeof tab); uint32_t n1 = N;
        c.line = I2C_SDA; build(&c); CHECK_EQ(N, n1);
        CHECK(fabs(rate() / 8 / 100000 - 1) < 0.001);
        int n = i2c_decode(tab2, tab, N, b, &a, &s, &p, &v);
        CHECK_EQ(s, 1); CHECK_EQ(p, 1); CHECK_EQ(v, 0); CHECK_EQ(b[0], 0xA0);
        CHECK_EQ(n, bad ? 1 : 13); CHECK_EQ(a, bad ? 0 : 13);
        if (!bad) CHECK(memcmp(b + 1, "DSO-510 TEST", 12) == 0);
    }
}

static void t_spi(void) {
    static uint16_t sck[SIG_N_MAX], mosi[SIG_N_MAX];
    sig_cfg_t c;
    sig_defaults(&c); sig_select(&c, SIG_SPI);
    for (int bad = 0; bad < 2; bad++) {
        c.fault = bad ? SIG_F_BAD : 0;
        c.line = SPI_SCK; build(&c); memcpy(sck, tab, sizeof tab); uint32_t n1 = N;
        c.line = SPI_MOSI; build(&c); memcpy(mosi, tab, sizeof tab); CHECK_EQ(N, n1);
        c.line = SPI_CS; build(&c); CHECK_EQ(N, n1);
        uint8_t b[20] = {0}; int bits = 0, outside = 0;
        for (uint32_t i = 1; i < N; i++) if (sck[i - 1] < 1500 && sck[i] > 1500) {
            if (tab[i] > 1500) outside++;
            if (bits < 160) b[bits / 8] = (uint8_t)(b[bits / 8] << 1 | (mosi[i] > 1500));
            bits++;
        }
        CHECK_EQ(outside, 0); CHECK_EQ(bits, bad ? 95 : 96);
        CHECK(memcmp(b, "DSO-510 TEST", bad ? 11 : 12) == 0);
    }
}

static void t_onewire(void) {
    sig_cfg_t c; sig_defaults(&c); sig_select(&c, SIG_ONEWIRE);
    for (int bad = 0; bad < 2; bad++) {
        c.fault = bad ? SIG_F_BAD : 0; build(&c);
        double t = next_edge(0, 0), r = next_edge(t, 1);
        CHECK(r - t >= 479 && r - t <= 640);
        CHECK_EQ(!hi_at(r + 70), !bad);                /* the master samples presence 70 us after release */
        CHECK(hi_at(r + 300));
        t = r + 400; uint32_t v = 0;
        for (int i = 0; i < 16; i++) { t = next_edge(t, 0); v |= (uint32_t)hi_at(t + 15) << i; t = next_edge(t, 1); }
        CHECK_EQ(v, 0x44CC);
    }
}

static int can_decode(double bps, uint32_t *id, uint8_t *data, int *stuff_err, int *crc_ok, int *ack) {
    double bit = 1e6 / bps, t = next_edge(0, 0);
    int seq[200], n = 0, run = 0, last = -1, k = 0, need = 19;
    *stuff_err = 0;
    while (n < need && k < 190) {
        int b = hi_at(t + (k++ + 0.5) * bit);
        if (run == 5) { if (b == last) (*stuff_err)++; run = 1; last = b; continue; }
        if (b == last) run++; else { run = 1; last = b; }
        seq[n++] = b;
        if (n == 19) need = 19 + 8 * (seq[15] * 8 + seq[16] * 4 + seq[17] * 2 + seq[18]) + 15;
    }
    if (run == 5) k++;                                 /* stuff bit after the last CRC bit */
    *id = 0; for (int i = 1; i < 12; i++) *id = *id << 1 | (uint32_t)seq[i];
    int dl = (need - 34) / 8;
    for (int i = 0; i < dl; i++) { data[i] = 0; for (int j = 0; j < 8; j++) data[i] = (uint8_t)(data[i] << 1 | seq[19 + 8 * i + j]); }
    /* polynomial division over the whole frame including the CRC leaves 0 */
    uint32_t r = 0;
    for (int i = 0; i < need; i++) { r = r << 1 | (uint32_t)seq[i]; if (r & 0x8000) r ^= 0xC599; }
    *crc_ok = (r & 0x7FFF) == 0;
    *ack = hi_at(t + (k + 0.5) * bit) && !hi_at(t + (k + 1.5) * bit) && hi_at(t + (k + 2.5) * bit);
    for (int i = 3; i < 10; i++) if (!hi_at(t + (k + i + 0.5) * bit)) *ack = 0;
    return dl;
}
static void t_can(void) {
    static const char *msg[] = {"DSO-510 TEST    ", "A               ", "UUUUUUUU        ", "~~~~~~~~        ", "@@@@@@@@        "};
    sig_cfg_t c; uint32_t id; uint8_t d[16]; int se, ok, ack;
    sig_defaults(&c); sig_select(&c, SIG_CAN);
    for (int o = 0; o < sig_opts(SIG_CAN); o++) for (int m = 0; m < 5; m++) for (int bad = 0; bad < 2; bad++) {
        c.opt = (uint8_t)o; memcpy(c.text, msg[m], 17); c.fault = bad ? SIG_F_BAD : 0; build(&c);
        int n = can_decode(sig_opt_value(SIG_CAN, o), &id, d, &se, &ok, &ack);
        CHECK_EQ(id, 0x123); CHECK_EQ(se, 0); CHECK_EQ(ok, !bad); CHECK_EQ(ack, 1);
        CHECK_EQ(n, m == 1 ? 1 : 8); CHECK(memcmp(d, msg[m], (size_t)n) == 0);
    }
}

static void t_dmx(void) {
    sig_cfg_t c; uint8_t b[40]; int fe;
    sig_defaults(&c); sig_select(&c, SIG_DMX);
    for (int bad = 0; bad < 2; bad++) {
        c.fault = bad ? SIG_F_BAD : 0; build(&c);
        double t = next_edge(0, 0), r = next_edge(t, 1);
        CHECK_EQ(r - t >= 88, !bad);
        int n = uart_decode(250000, r + 1, b, 40, &fe);
        CHECK_EQ(n, 17); CHECK_EQ(fe, 0); CHECK_EQ(b[0], 0);
        for (int i = 0; i < 16; i++) CHECK_EQ(b[i + 1], i * 17);
    }
}

static void t_ir(void) {
    sig_cfg_t c; sig_defaults(&c); sig_select(&c, SIG_IR);
    for (int bad = 0; bad < 2; bad++) {
        c.fault = bad ? SIG_F_BAD : 0; build(&c);
        CHECK_NEAR(len_us(), 108000, 50);
        CHECK_NEAR(next_edge(0, 1), 9000, 150);
        double t = next_edge(9200, 0); CHECK_NEAR(t, 13500, 150);
        uint32_t v = 0;
        for (int i = 0; i < 32; i++) { double r = next_edge(t, 1), f = next_edge(r, 0); v |= (uint32_t)(f - r > 1100) << i; t = f; }
        CHECK_EQ(v & 0xFFFFFF, 0x45FF00);
        CHECK_EQ(((v >> 16 & 0xFF) ^ (v >> 24)) == 0xFF, !bad);
    }
}

static void t_analogue(void) {
    sig_cfg_t c; sig_defaults(&c); sig_select(&c, SIG_SERVO);
    for (int o = 0; o < 5; o++) { c.opt = (uint8_t)o; build(&c); CHECK_NEAR(len_us(), 20000, 5);
                                  CHECK_NEAR(next_edge(0, 0), sig_opt_value(SIG_SERVO, o), 11); }
    c.fault = SIG_F_BAD; build(&c); CHECK_NEAR(next_edge(0, 0), 2700, 11);
    c.fault = 0; sig_select(&c, SIG_ECG);
    for (int o = 0; o < sig_opts(SIG_ECG); o++) for (int bad = 0; bad < 2; bad++) {
        c.opt = (uint8_t)o; c.fault = bad ? SIG_F_BAD : 0; build(&c);
        double beats = 0; int mx = 0, step = 0;
        for (uint32_t i = 0; i < N; i++) {
            int prev = tab[(i + N - 1) % N], hi = gen_code_mv(3000);
            if (prev < hi * 7 / 10 && tab[i] >= hi * 7 / 10) beats++;
            if (tab[i] > mx) mx = tab[i];
            if (i == 0 && abs(prev - tab[0]) > step) step = abs(prev - tab[0]);
        }
        CHECK_EQ(beats, 4); CHECK(mx <= gen_code_mv(3000)); CHECK(step < 60);      /* no jump where the loop closes */
        CHECK_NEAR(4 * 60e6 / len_us(), sig_opt_value(SIG_ECG, o), 0.5);
    }
    sig_select(&c, SIG_NOISE); build(&c);
    double sum = 0; int mn = 4095, mx = 0;
    for (uint32_t i = 0; i < N; i++) { sum += tab[i]; if (tab[i] < mn) mn = tab[i]; if (tab[i] > mx) mx = tab[i]; }
    CHECK_NEAR(sum / N, gen_code_mv(3000) / 2.0, 60); CHECK(mx - mn > 2500);
}

static void t_limits(void) {                           /* everything fits, at every setting, and stays inside the level */
    sig_cfg_t c;
    uint32_t longest = 0;
    for (int s = 0; s < SIG_NUM; s++) for (int o = 0; o < sig_opts(s); o++) for (int l = 0; l < sig_lines(s); l++)
        for (int f = 0; f < SIG_F_NUM; f++) for (int lv = SIG_LEVEL_MIN; lv <= SIG_LEVEL_MAX; lv += 13) {
            sig_defaults(&c); sig_select(&c, s); memset(c.text, 'U', 16);
            c.opt = (uint8_t)o; c.line = (uint8_t)l; c.fault = (uint8_t)f; c.level_dv = (uint8_t)lv;
            build(&c);
            if (N > longest) longest = N;
            int mx = 0; for (uint32_t i = 0; i < N; i++) if (tab[i] > mx) mx = tab[i];
            CHECK(mx <= gen_code_mv(lv * 100) * 107 / 100 && mx <= 4095);
        }
    printf("signals: longest table %u of %u samples\n", longest, SIG_N_MAX);
    sig_defaults(&c);
    CHECK_EQ(sig_build(&c, tab, 100, &P), 0); CHECK_EQ(P.n, 0);          /* too small a table is refused */
    for (int s = 0; s < SIG_NUM; s++) {
        CHECK(strlen(sig_name(s)) <= 9); CHECK(strlen(sig_hint(s)) <= 28);
        for (int f = 0; f < SIG_F_NUM; f++) CHECK(strlen(sig_fault_name(s, f)) <= 12);
    }
    memset(&c, 0xFF, sizeof c); sig_clamp(&c);
    CHECK_EQ(c.sig, SIG_UART); CHECK_EQ(c.level_dv, 31); CHECK_EQ(c.fault, 0); CHECK_EQ(c.text[16], 0); CHECK_EQ(c.text[3], ' ');
}

static void t_store(void) {
    sig_cfg_t a, b; uint8_t o[SIG_BLOCK_LEN];
    sig_defaults(&a); sig_select(&a, SIG_CAN); a.on = 1; a.opt = 1; a.fault = 2; a.level_dv = 25; memcpy(a.text, "Ala ma kota     ", 17);
    sig_pack(o, &a); sig_defaults(&b);
    CHECK_EQ(sig_unpack(o, &b), 1); CHECK(memcmp(&a, &b, sizeof a) == 0);
    for (unsigned i = 0; i < SIG_BLOCK_LEN; i++) { o[i] ^= 1; CHECK_EQ(sig_unpack(o, &b), 0); o[i] ^= 1; }
    CHECK(memcmp(&a, &b, sizeof a) == 0);
}

static kev_t K(int t, int k) { kev_t e; memset(&e, 0, sizeof e); e.type = (uint8_t)t; e.key = (uint8_t)k; return e; }
static uint32_t key(scope_state_t *s, int k) { return control_handle(s, K(KEV_SHORT, k)); }

static void t_menu(void) {
    const uint32_t R = CHG_GEN | CHG_GENPAGE | CHG_BARS;
    scope_state_t s; state_defaults(&s);
    CHECK_EQ(s.sig.on, 0);
    control_handle(&s, K(KEV_LONG, KEY_MODE)); key(&s, KEY_UP);
    CHECK_EQ(s.menu_item, 9);
    CHECK_EQ(key(&s, KEY_WHEEL_PRESS), CHG_SCREEN); CHECK_EQ(s.sig_open, 1); CHECK_EQ(s.menu_open, 0);
    CHECK_EQ(key(&s, KEY_WHEEL_R), R); CHECK_EQ(s.sig.on, 1);
    CHECK_EQ(key(&s, KEY_DOWN), CHG_GENPAGE); CHECK_EQ(key(&s, KEY_WHEEL_R), R); CHECK_EQ(s.sig.sig, SIG_I2C);
    key(&s, KEY_WHEEL_L); key(&s, KEY_WHEEL_L); CHECK_EQ(s.sig.sig, SIG_NOISE);
    key(&s, KEY_WHEEL_R); CHECK_EQ(s.sig.sig, SIG_UART); CHECK_EQ(s.sig.opt, 3);
    key(&s, KEY_DOWN); key(&s, KEY_WHEEL_R); CHECK_EQ(s.sig.opt, 4);
    key(&s, KEY_DOWN); CHECK_EQ(key(&s, KEY_WHEEL_R), 0);                /* one wire: nothing to choose */
    key(&s, KEY_DOWN); key(&s, KEY_WHEEL_R); CHECK_EQ(s.sig.level_dv, 31); CHECK_EQ(key(&s, KEY_WHEEL_R), 0);
    key(&s, KEY_DOWN); key(&s, KEY_WHEEL_L); CHECK_EQ(s.sig.fault, SIG_F_BAD);
    key(&s, KEY_DOWN); key(&s, KEY_WHEEL_R); CHECK_EQ(s.sig.text[0], 'E');
    CHECK_EQ(key(&s, KEY_WHEEL_PRESS), CHG_GENPAGE); key(&s, KEY_WHEEL_L); CHECK_EQ(s.sig.text[1], 'R');
    s.sig.text[1] = ' '; key(&s, KEY_WHEEL_L); CHECK_EQ(s.sig.text[1], '~'); key(&s, KEY_WHEEL_R); CHECK_EQ(s.sig.text[1], ' ');
    for (int i = 0; i < 15; i++) key(&s, KEY_WHEEL_PRESS);
    CHECK_EQ(s.sig_cur, 0);
    CHECK_EQ(control_handle(&s, K(KEV_LONG, KEY_POWER)), ACT_POWEROFF);
    CHECK_EQ(key(&s, KEY_MODE), CHG_SCREEN); CHECK_EQ(s.sig_open, 0); CHECK_EQ(s.sig.on, 1);
    /* quick control */
    s.ctl = CTL_GEN; uint32_t f = s.gen.freq_hz;
    CHECK_EQ(key(&s, KEY_WHEEL_R), CHG_GEN | CHG_BARS); CHECK_EQ(s.sig.opt, 5); CHECK_EQ(s.gen.freq_hz, f);
    CHECK_EQ(key(&s, KEY_DOWN), CHG_GEN | CHG_BARS); CHECK_EQ(s.sig.sig, SIG_I2C);
    /* touching the generator page hands the output back */
    s.gen_open = 1; s.gen_item = 2; key(&s, KEY_WHEEL_R); CHECK_EQ(s.sig.on, 0); CHECK(s.gen.freq_hz != f);
}

void test_signals(void) {
    t_uart(); t_i2c(); t_spi(); t_onewire(); t_can(); t_dmx(); t_ir(); t_analogue(); t_limits(); t_store(); t_menu();
}
