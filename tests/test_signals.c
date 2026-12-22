/* The protocol signals are read back by decoders written independently of the encoder: each works on the sample
   table and its real playing rate, as a logic analyser would. */
#include "test.h"
#include "signals.h"
#include "control.h"
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>

static uint16_t tab[SIG_N_MAX], tab2[SIG_N_MAX];
static sig_plan_t P;
static uint32_t N, SEQ;

static double rate(void) { return 240e6 / ((double)(P.psc + 1) * (P.arr + 1)); }
static int hi_at(double us) {                          /* logic level at a time, table looped */
    long i = (long)floor(us * 1e-6 * rate());
    return tab[((i % (long)N) + (long)N) % (long)N] > 1500;
}
static void build(sig_cfg_t *c) { N = sig_build(c, SEQ, tab, SIG_N_MAX, &P); CHECK(N > 0); CHECK_EQ(N, P.n);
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

/* NEC / Samsung receiver output: measures mark and space lengths */
static uint32_t ir_pulse(int samsung) {
    double head = samsung ? 4500 : 9000;
    CHECK_NEAR(next_edge(0, 1), head, 150);
    double t = next_edge(head + 200, 0); CHECK_NEAR(t, head + 4500, 150);
    uint32_t v = 0;
    for (int i = 0; i < 32; i++) { double r = next_edge(t, 1), f = next_edge(r, 0); v |= (uint32_t)(f - r > 1100) << i; t = f; }
    return v;
}
static int rc5(int *err) {                             /* Manchester, active low: 1 = high then low */
    int v = 0; *err = 0;
    double t0 = next_edge(0, 0) - 889;                 /* first bit is 1: its mark is the second half */
    for (int i = 0; i < 14; i++) {
        double t = t0 + i * 1778;
        int a = t + 444 < 0 ? 1 : hi_at(t + 444), b = hi_at(t + 1333);
        if (a == b) (*err)++;
        v = v << 1 | a;
    }
    return v;
}
static void t_ir(void) {
    static const uint16_t code[] = {0x0045, 0xFF00, 0x1234, 0xE0E0};
    sig_cfg_t c; sig_defaults(&c); sig_select(&c, SIG_IR);
    for (int k = 0; k < 4; k++) for (int bad = 0; bad < 2; bad++) {
        uint32_t ad = code[k] >> 8, cm = code[k] & 255; int e;
        c.ir_code = code[k]; c.fault = bad ? SIG_F_BAD : 0; c.line = IR_RX;
        c.opt = IR_NEC; build(&c); CHECK_EQ(P.every_ms, 108); CHECK(len_us() < 100000);
        uint32_t v = ir_pulse(0);
        CHECK_EQ(v & 0xFFFFFF, ad | (ad ^ 255) << 8 | cm << 16); CHECK_EQ(((v >> 16 & 255) ^ (v >> 24)) == 255, !bad);
        c.opt = IR_SAMSUNG; build(&c); v = ir_pulse(1);
        CHECK_EQ(v & 0xFFFFFF, ad | ad << 8 | cm << 16); CHECK_EQ(((v >> 16 & 255) ^ (v >> 24)) == 255, !bad);
        c.opt = IR_RC5; build(&c); int r = rc5(&e);
        CHECK_EQ(e, bad); if (!bad) CHECK_EQ(r, 0x3000 | (ad & 31) << 6 | (cm & 63));
        /* LED drive: rectifying the carrier gives the receiver signal back */
        for (int o = 0; o < 3; o++) {
            c.opt = (uint8_t)o; c.line = IR_LED; build(&c);
            int cyc = 0; double first = -1, last = 0;
            for (uint32_t i = 0; i < N; i++) if (tab[i] > 1500 && (!i || tab[i - 1] < 1500)) { if (first < 0) first = i; else if (i - first < 100) { cyc++; last = i; } }
            CHECK_NEAR(cyc / ((last - first) / rate()), o == IR_RC5 ? 36000 : 38000, 200);
            CHECK(tab[N - 1] == 0);                    /* the LED is off between frames */
            for (uint32_t i = 0; i + 1 < N; i++) tab2[i] = (tab[i] > 1500 || tab[i + 1] > 1500 || (i && tab[i - 1] > 1500 && i + 2 < N && tab[i + 2] > 1500)) ? 0 : 4000;
            tab2[N - 1] = 4000; memcpy(tab, tab2, sizeof tab);
            if (o == IR_NEC) { v = ir_pulse(0); CHECK_EQ(v & 0xFFFFFF, ad | (ad ^ 255) << 8 | cm << 16); }
            if (o == IR_SAMSUNG) { v = ir_pulse(1); CHECK_EQ(v & 0xFFFFFF, ad | ad << 8 | cm << 16); }
            if (o == IR_RC5 && !bad) { CHECK_EQ(rc5(&e), 0x3000 | (ad & 31) << 6 | (cm & 63)); CHECK_EQ(e, 0); }
        }
    }
}

static void t_rf(void) {
    static const uint32_t code[] = {0x5A5A51, 0, 0xFFFFFF, 0x123456};
    sig_cfg_t c; sig_defaults(&c); sig_select(&c, SIG_RF);
    for (int o = 0; o < 4; o++) for (int k = 0; k < 4; k++) for (int l = 0; l < 2; l++) for (int bad = 0; bad < 2; bad++) {
        c.opt = (uint8_t)o; c.line = (uint8_t)l; c.rf_code = code[k]; c.fault = bad ? SIG_F_BAD : 0; build(&c);
        double T = sig_opt_value(SIG_RF, o), t, h = 0, lo = 0; uint32_t v = 0; int err = 0, n = l ? 12 : 24;
        CHECK_EQ(P.every_ms, 0);
        /* find the long gap, then read the pulses that follow it */
        t = 0; do { t = next_edge(t, 0); double u = next_edge(t, 1); lo = u - t; t = u; } while (lo < 20 * T);
        CHECK_NEAR(lo / T, l ? 36 : 31, 0.3);
        if (l) t = next_edge(t, 0);                    /* start pulse */
        for (int i = 0; i < n; i++) {
            double e1 = next_edge(t, l ? 1 : 0), e2 = next_edge(e1, l ? 0 : 1);
            if (l) { lo = (e1 - t) / T; h = (e2 - e1) / T; } else { h = (e1 - t) / T; lo = (e2 - e1) / T; }
            int one = l ? lo > h : h > lo;
            double wh = l ? (one ? 1 : 2) : (one ? 3 : 1), wl = l ? 3 - wh : 4 - wh;
            if (fabs(h - wh) > 0.3 || (fabs(lo - wl) > 0.3 && !(l == 0 && i == n - 1))) err++;
            v = v << 1 | (uint32_t)one; t = e2;
        }
        CHECK_EQ(err > 0, bad); if (!bad) CHECK_EQ(v, l ? code[k] & 0xFFF : code[k]);
    }
}

static int nmea_ok(const char *s) {                    /* checksum of one sentence */
    int x = 0; if (*s++ != '$') return 0;
    while (*s && *s != '*') x ^= *s++;
    return *s == '*' && strtol(s + 1, 0, 16) == x;
}
static void t_gps(void) {
    static const int32_t pos[][2] = {{522297, 210122}, {-338688, 1512093}, {515007, -1246}, {900000, -1800000}, {0, 9999}};
    sig_cfg_t c; uint8_t b[256]; int fe;
    sig_defaults(&c); sig_select(&c, SIG_GPS);
    for (int o = 0; o < 4; o++) for (int k = 0; k < 5; k++) for (int bad = 0; bad < 2; bad++) {
        c.opt = (uint8_t)o; c.lat_e4 = pos[k][0]; c.lon_e4 = pos[k][1]; c.fault = bad ? SIG_F_BAD : 0;
        SEQ = 3725; build(&c); SEQ = 0;
        CHECK_EQ(P.every_ms, 1000); CHECK(len_us() < 900000); CHECK(tab[N - 1] > 1500);
        int n = uart_decode(sig_opt_value(SIG_GPS, o), 0, b, 255, &fe); b[n] = 0; CHECK_EQ(fe, 0);
        char *g = (char *)b, *r = strstr(g, "\r\n$GPRMC"); CHECK(r != 0); if (!r) return;
        r += 2; CHECK(strcmp(r + strlen(r) - 2, "\r\n") == 0);
        CHECK(nmea_ok(g)); CHECK(nmea_ok(r)); CHECK(strncmp(g, "$GPGGA,130205.00,", 17) == 0);
        double la, lo; char ns, ew, st; int q = -1;
        if (bad) { CHECK(strstr(r, "130205.00,V,") != 0); CHECK(strstr(g, ",,,,,0,00,") != 0); continue; }
        CHECK_EQ(sscanf(g + 17, "%lf,%c,%lf,%c,%d", &la, &ns, &lo, &ew, &q), 5); CHECK_EQ(q, 1);
        la = floor(la / 100) + fmod(la, 100) / 60; lo = floor(lo / 100) + fmod(lo, 100) / 60;
        CHECK_NEAR(ns == 'S' ? -la : la, pos[k][0] / 1e4, 1e-5); CHECK_NEAR(ew == 'W' ? -lo : lo, pos[k][1] / 1e4, 1e-5);
        CHECK_EQ(sscanf(r + 17, "%c,%lf,%c", &st, &la, &ns), 3); CHECK_EQ(st, 'A');
        int commas = 0; for (char *q2 = g; q2 < r; q2++) commas += *q2 == ','; CHECK_EQ(commas, 14);
        commas = 0; for (char *q2 = r; *q2; q2++) commas += *q2 == ','; CHECK_EQ(commas, 12);
    }
}

/* APRS: a receiver of its own - tone correlators, clock recovery from the tone changes, NRZI, HDLC, CRC */
static int aprs_rx(uint8_t *out, int *good) {
    static float x[SIG_N_MAX]; static int d[SIG_N_MAX];
    double fs = rate(), mean = 0; int w = (int)(fs / 1200 + 0.5), best = 0; *good = 0;
    for (uint32_t i = 0; i < N; i++) mean += tab[i];
    for (uint32_t i = 0; i < N; i++) x[i] = (float)(tab[i] - mean / N);
    for (uint32_t i = 0; i + (uint32_t)w < N; i++) {
        double e[2];
        for (int f = 0; f < 2; f++) { double c = 0, s = 0, om = 2 * 3.14159265358979 * (f ? 2200 : 1200) / fs;
            for (int k = 0; k < w; k++) { c += x[i + (uint32_t)k] * cos(om * k); s += x[i + (uint32_t)k] * sin(om * k); } e[f] = c * c + s * s; }
        d[i] = e[1] > e[0];
    }
    double ph = 0; int prev = d[0], lastbit = d[0], ones = 0, nb = 0, in = 0; uint8_t buf[200] = {0};
    for (uint32_t i = 1; i + (uint32_t)w < N; i++) {
        if (d[i] != prev) { ph += (0.0 - (ph > 0.5 ? ph - 1 : ph)) * 0.5; prev = d[i]; }   /* pull changes to phase 0 */
        double o = ph; ph += 1200 / fs;
        if (o < 0.5 && ph >= 0.5) {
            int b = d[i] == lastbit; lastbit = d[i];
            if (b) { ones++; if (ones > 6) in = 0; }
            if (!b && ones == 6) {                     /* flag: 7 of its bits are already in the buffer */
                int bytes = (nb - 7) / 8;
                if (in && nb - 7 >= 136 && (nb - 7) % 8 == 0) {
                    unsigned crc = 0xFFFF; for (int k = 0; k < bytes; k++) { crc ^= buf[k]; for (int m = 0; m < 8; m++) crc = crc & 1 ? crc >> 1 ^ 0x8408 : crc >> 1; }
                    best = bytes - 2; memcpy(out, buf, (size_t)best); if (crc == 0xF0B8) (*good)++;
                }
                in = 1; nb = 0; ones = 0; memset(buf, 0, sizeof buf);
            } else if (!b && ones == 5) ones = 0;      /* stuffed bit */
            else { if (in && nb < 1500) { buf[nb / 8] |= (uint8_t)(b << (nb % 8)); nb++; } if (!b) ones = 0; }
        }
        if (ph >= 1) ph -= 1;
    }
    return best;
}
static void t_aprs(void) {
    static const struct { const char *call, *txt; int32_t la, lo; const char *src; int ssid; const char *info; } T[] = {
        {"N0CALL-7 ", "DSO-510 TEST    ", 522297, 210122, "N0CALL", 7, "!5213.78N/02100.73E[DSO-510 TEST"},
        {"SP5ABC-15", "~~~~~~~~~~~~~~~~", -338688, -1512093, "SP5ABC", 15, "!3352.13S/15112.56W[~~~~~~~~~~~~~~~~"},
        {"SQ1A     ", "                ", 0, 9999, "SQ1A  ", 0, "!0000.00N/00059.99E[ "},
        {"UUUUUU-0 ", "????????????????", 900000, 1800000, "UUUUUU", 0, "!9000.00N/18000.00E[????????????????"},
    };
    sig_cfg_t c; uint8_t f[200]; int good; uint32_t longest = 0;
    sig_defaults(&c); sig_select(&c, SIG_APRS);
    for (int k = 0; k < 4; k++) for (int ft = 0; ft < SIG_F_NUM; ft++) {
        memcpy(c.call, T[k].call, 10); memcpy(c.text, T[k].txt, 17); c.lat_e4 = T[k].la; c.lon_e4 = T[k].lo; c.fault = (uint8_t)ft;
        build(&c); if (N > longest) longest = N;
        CHECK_EQ(P.every_ms, 5000); CHECK_NEAR(rate(), 13200, 5); CHECK_NEAR(tab[N - 1], gen_code_mv(3000) / 2, 260);
        int n = aprs_rx(f, &good), L = (int)strlen(T[k].info);
        CHECK_EQ(good, ft != SIG_F_BAD); CHECK_EQ(n, 16 + L);
        CHECK_EQ(f[13] & 1, 1); CHECK_EQ(f[13] >> 1 & 15, T[k].ssid); CHECK_EQ(f[14], 0x03); CHECK_EQ(f[15], 0xF0);
        for (int i = 0; i < 6; i++) { CHECK_EQ(f[i] >> 1, "APZ510"[i]); CHECK_EQ(f[7 + i] >> 1, T[k].src[i]); CHECK_EQ(f[i] & 1, 0); }
        if (n == 16 + L) CHECK(memcmp(f + 16, T[k].info, (size_t)L) == 0);
    }
    printf("aprs: longest packet %u samples\n", longest);
}

static void t_fields(void) {
    sig_cfg_t c; char b[24]; sig_defaults(&c); sig_select(&c, SIG_APRS);
    CHECK_EQ(sig_field_text(&c, SIG_FLD_POS, b), 18); CHECK_STR(b, "52.2297N 021.0122E");
    int cur = 0, seen = 0; do { cur = sig_field_next(&c, SIG_FLD_POS, cur); CHECK(b[cur] != '.' && b[cur] != ' '); seen++; } while (cur && seen < 30);
    CHECK_EQ(seen, 15);
    sig_field_edit(&c, SIG_FLD_POS, 0, 1); CHECK_EQ(c.lat_e4, 622297);
    sig_field_edit(&c, SIG_FLD_POS, 0, 1); sig_field_edit(&c, SIG_FLD_POS, 0, 1); sig_field_edit(&c, SIG_FLD_POS, 0, 1); CHECK_EQ(c.lat_e4, 22297);   /* 9x is out of range */
    sig_field_edit(&c, SIG_FLD_POS, 6, -1); CHECK_EQ(c.lat_e4, 22296); sig_field_edit(&c, SIG_FLD_POS, 7, 1); CHECK_EQ(c.lat_e4, -22296);
    sig_field_edit(&c, SIG_FLD_POS, 9, 1); CHECK_EQ(c.lon_e4, 1210122); sig_field_edit(&c, SIG_FLD_POS, 17, 1); CHECK_EQ(c.lon_e4, -1210122);
    sig_field_edit(&c, SIG_FLD_POS, 16, 1); CHECK_EQ(c.lon_e4, -1210123);
    for (int i = 0; i < 18; i++) for (int k = 0; k < 25; k++) { sig_field_edit(&c, SIG_FLD_POS, i, k % 3 ? 1 : -1); CHECK(abs(c.lat_e4) <= 900000 && abs(c.lon_e4) <= 1800000); }
    sig_field_edit(&c, SIG_FLD_ID, 0, 1); CHECK_EQ(c.call[0], 'O'); sig_field_edit(&c, SIG_FLD_ID, 8, -1); CHECK_EQ(c.call[8], '-');
    sig_select(&c, SIG_RF); sig_field_text(&c, SIG_FLD_ID, b); CHECK_STR(b, "5A5A51");
    sig_field_edit(&c, SIG_FLD_ID, 1, 6); CHECK_EQ(c.rf_code, 0x505A51); sig_field_edit(&c, SIG_FLD_ID, 1, -1); CHECK_EQ(c.rf_code, 0x5F5A51);
    c.line = RF_HT12; sig_field_text(&c, SIG_FLD_ID, b); CHECK_STR(b, "A51"); sig_field_edit(&c, SIG_FLD_ID, 0, 1); CHECK_EQ(c.rf_code, 0x5F5B51);
    sig_select(&c, SIG_IR); sig_field_text(&c, SIG_FLD_ID, b); CHECK_STR(b, "0045"); sig_field_edit(&c, SIG_FLD_ID, 3, 1); CHECK_EQ(c.ir_code, 0x46);
    CHECK_EQ(sig_field_text(&c, SIG_FLD_TEXT, b), 0);
    CHECK_STR(sig_opt_text(SIG_UART, 7, b), "115200 bd"); CHECK_STR(sig_opt_text(SIG_IR, 1, b), "Samsung");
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
    for (int s = 0; s < SIG_NUM; s++) for (int o = 0; o < sig_opts(s) && s != SIG_CUSTOM; o++) for (int l = 0; l < sig_lines(s); l++)
        for (int f = 0; f < SIG_F_NUM; f++) for (int lv = SIG_LEVEL_MIN; lv <= SIG_LEVEL_MAX; lv += 13) {
            sig_defaults(&c); sig_select(&c, s); memset(c.text, '~', 16); memset(c.call, 'Z', 9);
            c.opt = (uint8_t)o; c.line = (uint8_t)l; c.fault = (uint8_t)f; c.level_dv = (uint8_t)lv;
            build(&c);
            if (N > longest) longest = N;
            int mx = 0; for (uint32_t i = 0; i < N; i++) if (tab[i] > mx) mx = tab[i];
            CHECK(mx <= gen_code_mv(lv * 100) * 107 / 100 && mx <= 4095);
        }
    printf("signals: longest table %u of %u samples\n", longest, SIG_N_MAX);
    sig_defaults(&c);
    CHECK_EQ(sig_build(&c, 0, tab, 100, &P), 0); CHECK_EQ(P.n, 0);          /* too small a table is refused */
    for (int s = 0; s < SIG_NUM; s++) {
        CHECK(strlen(sig_name(s)) <= 9); CHECK(strlen(sig_hint(s)) <= 28);
        for (int f = 0; f < SIG_F_NUM; f++) CHECK(strlen(sig_fault_name(s, f)) <= 12);
    }
    memset(&c, 0xFF, sizeof c); sig_clamp(&c);
    CHECK_EQ(c.sig, SIG_UART); CHECK_EQ(c.level_dv, 31); CHECK_EQ(c.fault, 0); CHECK_EQ(c.text[16], 0); CHECK_EQ(c.text[3], ' ');
    CHECK_EQ(c.call[0], ' '); CHECK_EQ(c.rf_code, 0xFFFFFF); CHECK_EQ(c.lat_e4, -1);
}

static void t_store(void) {
    sig_cfg_t a, b; uint8_t o[SIG_BLOCK_LEN];
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);      /* padding too: compared with memcmp */
    sig_defaults(&a); sig_select(&a, SIG_CAN); a.on = 1; a.opt = 1; a.fault = 2; a.level_dv = 25; memcpy(a.text, "Ala ma kota     ", 17);
    memcpy(a.call, "SP5ABC-9 ", 10); a.lat_e4 = -123456; a.lon_e4 = 1799999; a.rf_code = 0xABCDEF; a.ir_code = 0x1234;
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
    key(&s, KEY_WHEEL_L); key(&s, KEY_WHEEL_L); CHECK_EQ(s.sig.sig, SIG_NUM - 1);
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
    /* RUN switches the output on both pages, and does not stop the scope */
    s.sig_open = 1; CHECK_EQ(key(&s, KEY_RUN), R); CHECK_EQ(s.sig.on, 0); key(&s, KEY_RUN); CHECK_EQ(s.sig.on, 1); CHECK_EQ(s.run, 1); s.sig_open = 0;
    s.gen_open = 1; s.gen.on = 1; CHECK_EQ(key(&s, KEY_RUN), R); CHECK_EQ(s.gen.on, 1); CHECK_EQ(s.sig.on, 0);
    key(&s, KEY_RUN); CHECK_EQ(s.gen.on, 0); CHECK_EQ(s.run, 1); s.gen.on = 1; s.gen_open = 0; s.sig.on = 1;
    /* quick control */
    s.ctl = CTL_GEN; uint32_t f = s.gen.freq_hz;
    CHECK_EQ(key(&s, KEY_WHEEL_R), CHG_GEN | CHG_BARS); CHECK_EQ(s.sig.opt, 5); CHECK_EQ(s.gen.freq_hz, f);
    CHECK_EQ(key(&s, KEY_DOWN), CHG_GEN | CHG_BARS); CHECK_EQ(s.sig.sig, SIG_I2C);
    /* touching the generator page hands the output back */
    s.gen_open = 1; s.gen_item = 2; key(&s, KEY_WHEEL_R); CHECK_EQ(s.sig.on, 0); CHECK(s.gen.freq_hz != f);
}

#include "stream_proto.h"
#include "units.h"
static void t_proto(void) {
    uint32_t a[SP_ARGS]; int n;
    CHECK_EQ(sp_parse_args("STATE?", a, &n), SP_CMD_STATE); CHECK_EQ(sp_parse_args("SIG", a, &n), SP_CMD_SIG);
    CHECK_EQ(sp_parse_args("WAVE 4096 100000", a, &n), SP_CMD_WAVE); CHECK_EQ(n, 2); CHECK_EQ(a[0], 4096); CHECK_EQ(a[1], 100000);
    CHECK_EQ(sp_parse_args("GEN 1 0 1000 20 15 50 7", a, &n), SP_CMD_GEN); CHECK_EQ(n, 7); CHECK_EQ(a[2], 1000); CHECK_EQ(a[6], 7);
    CHECK_EQ(sp_parse_args("WAVE 1", a, &n), SP_CMD_BAD); CHECK_EQ(sp_parse_args("WAVE 1 2 3", a, &n), SP_CMD_BAD);
    CHECK_EQ(sp_parse_args("WAVE x 2", a, &n), SP_CMD_BAD); CHECK_EQ(sp_parse_args("GEN 1 2", a, &n), SP_CMD_BAD);
    CHECK_EQ(sp_parse_args("WAVE  1 2", a, &n), SP_CMD_BAD); CHECK_EQ(sp_parse_args("SIGX", a, &n), SP_CMD_BAD);
    CHECK_EQ(sp_parse_args("LOG 1000", a, &n), SP_CMD_LOG); CHECK_EQ(a[0], 1000);   /* old commands still work */
    CHECK_EQ(sp_parse_args("INFO?", a, &n), SP_CMD_INFO); CHECK_EQ(sp_parse_args("", a, &n), SP_CMD_NONE);
    CHECK_EQ(sp_parse_args("WAVE 999999999999 1", a, &n), SP_CMD_BAD);
    CHECK_EQ(sp_parse_args("SCOPE 12 6 0", a, &n), SP_CMD_SCOPE); CHECK_EQ(n, 3); CHECK_EQ(a[1], 6);
    CHECK_EQ(sp_parse_args("SCOPE 12 6", a, &n), SP_CMD_BAD);
}

static void t_ctcss(void) {
    sig_cfg_t c; char b[24]; sig_defaults(&c); sig_select(&c, SIG_CTCSS);
    CHECK_EQ(sig_opts(SIG_CTCSS), 50); CHECK_STR(sig_opt_text(SIG_CTCSS, 0, b), "67.0 Hz"); CHECK_STR(sig_opt_text(SIG_CTCSS, 8, b), "88.5 Hz");
    for (int o = 0; o < 50; o++) for (int bad = 0; bad < 2; bad++) {
        c.opt = (uint8_t)o; c.fault = bad ? SIG_F_BAD : 0; build(&c);
        double want = (bad ? sig_opt_value(SIG_CTCSS, o) * 1015 / 1000 : sig_opt_value(SIG_CTCSS, o)) / 10.0, got = 2 * rate() / N;
        CHECK(fabs(got / want - 1) < 2e-4);                                    /* decoders need about 0.5 % */
        CHECK(abs((int)tab[0] - (int)tab[N - 1]) < 60);                         /* the loop closes smoothly */
        if (o > 0) CHECK(sig_opt_value(SIG_CTCSS, o) > sig_opt_value(SIG_CTCSS, o - 1));
    }
    sig_select(&c, SIG_CUSTOM); CHECK_EQ(sig_build(&c, 0, tab, SIG_N_MAX, &P), 0); CHECK_EQ(sig_has_fault(SIG_CUSTOM), 0);
}

/* The computer packs the same block (tools/studio.py): pin it as a vector. */
static void t_block_vector(void) {
    sig_cfg_t c; uint8_t o[SIG_BLOCK_LEN];
    memset(&c, 0, sizeof c); sig_defaults(&c); sig_select(&c, SIG_APRS);
    c.on = 1; c.opt = 2; c.level_dv = 25; c.fault = SIG_F_GLITCH; memcpy(c.call, "SP5ABC-9 ", 10); memcpy(c.text, "Hello studio    ", 17);
    c.lat_e4 = -123456; c.lon_e4 = 1799999; c.rf_code = 0xABCDEF; c.ir_code = 0x1234;
    sig_pack(o, &c);
    if (getenv("WRITE_VECTORS")) { FILE *f = fopen("vectors/sigblock.bin", "wb"); CHECK(f != 0); if (f) { fwrite(o, 1, sizeof o, f); fclose(f); } return; }
    uint8_t r[SIG_BLOCK_LEN + 1]; FILE *f = fopen("vectors/sigblock.bin", "rb"); CHECK(f != 0); if (!f) return;
    CHECK_EQ(fread(r, 1, sizeof r, f), SIG_BLOCK_LEN); fclose(f); CHECK(memcmp(r, o, SIG_BLOCK_LEN) == 0);
}

/* What the computer needs to show the same choices as the scope: written as JSON for tools/studio.py. */
static void t_catalog(void) {
    if (!getenv("WRITE_VECTORS")) return;
    FILE *f = fopen("../tools/signals.json", "w"); CHECK(f != 0); if (!f) return;
    char b[24], t[SIG_FIELD_MAX + 1];
    fprintf(f, "{\"block_len\": %u, \"level_min\": %d, \"level_max\": %d, \"faults\": [\"None\", \"Noise\", \"Glitches\", \"Bad\"],\n \"signals\": [\n", SIG_BLOCK_LEN, SIG_LEVEL_MIN, SIG_LEVEL_MAX);
    for (int s = 0; s < SIG_NUM; s++) {
        sig_cfg_t c; sig_defaults(&c); sig_select(&c, s);
        fprintf(f, "  {\"id\": %d, \"name\": \"%s\", \"hint\": \"%s\", \"opt_label\": \"%s\", \"line_label\": \"%s\", \"def_opt\": %d, \"def_line\": %d, \"opts\": [",
                s, sig_name(s), sig_hint(s), sig_opt_label(s), sig_line_label(s), c.opt, c.line);
        for (int o = 0; o < sig_opts(s); o++) fprintf(f, "%s\"%s\"", o ? ", " : "", sig_opt_text(s, o, b));
        fprintf(f, "], \"lines\": [");
        for (int l = 0; l < sig_lines(s); l++) fprintf(f, "%s\"%s\"", l ? ", " : "", sig_line_name(s, l));
        fprintf(f, "], \"fault\": %s, \"bad\": \"%s\", \"fields\": [", sig_has_fault(s) ? "true" : "false", sig_fault_name(s, SIG_F_BAD));
        int k = 0;
        for (int fl = 0; fl < SIG_FLD_NUM; fl++) if (sig_has_field(s, fl)) { sig_field_text(&c, fl, t); fprintf(f, "%s[%d, \"%s\"]", k++ ? ", " : "", fl, sig_field_label(s, fl)); }
        fprintf(f, "]}%s\n", s + 1 < SIG_NUM ? "," : "");
    }
    fprintf(f, " ],\n \"tdiv_ns\": [");
    for (int i = 0; i < NUM_TDIV; i++) fprintf(f, "%s%u", i ? ", " : "", tdiv_ns[i]);
    fprintf(f, "],\n \"vdiv_mv\": [");
    for (int i = 0; i < NUM_VDIV; i++) fprintf(f, "%s%u", i ? ", " : "", vdiv_mv[i]);
    fprintf(f, "]}\n");
    fclose(f);
}

void test_signals(void) {
    t_proto(); t_ctcss(); t_block_vector(); t_catalog();
    t_uart(); t_i2c(); t_spi(); t_onewire(); t_can(); t_dmx(); t_ir(); t_rf(); t_gps(); t_aprs(); t_fields(); t_analogue(); t_limits(); t_store(); t_menu();
}
