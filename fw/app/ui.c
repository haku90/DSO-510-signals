#include "ui.h"
#include "lcd.h"
#include "fmt.h"
#include "units.h"
#include "gen.h"

/* Theme */
#define T_BG     RGB565(6, 10, 16)       /* plot */
#define T_BAR    RGB565(20, 28, 40)      /* top and bottom bars, page titles */
#define T_PAGE   RGB565(12, 18, 28)      /* menu pages */
#define T_SEL    RGB565(24, 64, 92)      /* selected row */
#define T_GRID   RGB565(48, 62, 78)
#define T_AXIS   RGB565(84, 104, 124)
#define T_TEXT   RGB565(232, 238, 244)
#define T_MUTED  RGB565(136, 152, 168)
#define T_ACCENT RGB565(0, 208, 240)
#define T_TRACE  RGB565(255, 214, 40)    /* trace; edges and fast slopes are dimmer */
#define T_SLOPE  RGB565(196, 150, 16)
#define T_GLOW   RGB565(92, 72, 12)
#define T_TRIG   RGB565(255, 140, 40)
#define T_ON     RGB565(56, 208, 104)
#define T_STOP   RGB565(240, 72, 72)
#define BAR2_Y   220                     /* bottom bar */

static int code_to_y(int code) {
    int y = 227 - code;
    return y < 0 ? 0 : y > PLOT_H - 1 ? PLOT_H - 1 : y;
}

static inline uint16_t bg_px(int x, int y) {
    if (x == 0 || x == PLOT_W - 1 || y == 0 || y == PLOT_H - 1) return T_GRID;          /* frame */
    if (x == PLOT_W / 2 || y == PLOT_H / 2) {                                           /* axes: dotted, a tick each 1/5 division */
        return (x == PLOT_W / 2 ? y % 5 : x % 6) == 0 ? T_AXIS : ((x + y) & 1) ? T_GRID : T_BG;
    }
    if ((x >= PLOT_W / 2 - 2 && x <= PLOT_W / 2 + 2 && y % 5 == 0) || (y >= PLOT_H / 2 - 2 && y <= PLOT_H / 2 + 2 && x % 6 == 0)) return T_GRID;
    if ((x % 30) == 0 && (y % 5) == 0) return T_GRID;     /* 10 vertical divisions */
    if ((y % 25) == 0 && (x % 6) == 0) return T_GRID;     /* 8 horizontal divisions */
    return T_BG;
}

/* One column: rows y0..y1 lit, a soft row above and below; the middle of a steep slope is dimmer, as on a CRT. */
static uint16_t trace_px(int y, int y0, int y1, uint16_t bg) {
    if (y < y0 - 1 || y > y1 + 1) return bg;
    if (y < y0 || y > y1) return T_GLOW;
    return y1 - y0 > 12 && y > y0 + 2 && y < y1 - 2 ? T_SLOPE : T_TRACE;
}

static void draw_col(int x, int y0, int y1) {
    lcd_window(PLOT_X + x, PLOT_Y, PLOT_X + x, PLOT_Y + PLOT_H - 1);
    for (int y = 0; y < PLOT_H; y++) lcd_push(y1 < 0 ? bg_px(x, y) : trace_px(y, y0, y1, bg_px(x, y)));
}

void ui_draw_static(void) {
    lcd_fill(0, 0, LCD_W, 16, T_BAR);
    lcd_fill(0, 16, LCD_W, BAR2_Y - 16, T_BG);
    lcd_fill(0, BAR2_Y, LCD_W, LCD_H - BAR2_Y, T_BAR);
    for (int x = 0; x < PLOT_W; x++) draw_col(x, -1, -1);
}

void ui_draw_trace(const span_t *sp) {
    for (int x = 0; x < PLOT_W; x++) {
        if (sp[x].lo < 0) { draw_col(x, -1, -1); continue; }
        draw_col(x, code_to_y(sp[x].hi), code_to_y(sp[x].lo));
    }
}

/* Triangle pointing right (dir 1) or left (dir -1), 7 rows, its middle row at y; kept inside the plot's rows. */
static void side_marker(int x, int y, int dir, uint16_t c) {
    y = y < 3 ? 3 : y > PLOT_H - 4 ? PLOT_H - 4 : y;
    for (int r = -3; r <= 3; r++) {
        int w = 7 - 2 * (r < 0 ? -r : r);
        lcd_fill((uint16_t)(dir > 0 ? x : x + 7 - w), (uint16_t)(PLOT_Y + y + r), (uint16_t)w, 1, c);
    }
}

void ui_draw_markers(const scope_state_t *s) {
    lcd_fill(0, PLOT_Y, PLOT_X - 1, PLOT_H, T_BG);                                       /* 0 V: left margin */
    side_marker(1, code_to_y(ADC_CENTER + s->offset), 1, T_TRACE);
    lcd_fill(PLOT_X + PLOT_W + 1, PLOT_Y, LCD_W - PLOT_X - PLOT_W - 1, PLOT_H, T_BG);    /* trigger level: right margin */
    side_marker(PLOT_X + PLOT_W + 2, code_to_y(s->trig_level), -1, T_ACCENT);
    lcd_fill(PLOT_X - 3, 16, PLOT_W + 6, 4, T_BG);                                       /* trigger position: above the plot */
    for (int r = 0; r < 4; r++) lcd_fill((uint16_t)(PLOT_X + s->trig_pos - 3 + r), (uint16_t)(16 + r), (uint16_t)(7 - 2 * r), 1, T_TRIG);
}

/* Text on a filled label with cut corners, in the top bar. */
static void pill(int col, const char *t, uint16_t fg, uint16_t bg) {
    int e = lcd_text(col, 0, t, fg, bg);
    lcd_fill((uint16_t)(col * 8), 0, (uint16_t)((e - col) * 8), 1, T_BAR);
    lcd_fill((uint16_t)(col * 8), 15, (uint16_t)((e - col) * 8), 1, T_BAR);
    for (int k = 0; k < 2; k++) {
        lcd_fill((uint16_t)(k ? e * 8 - 1 : col * 8), 1, 1, 1, T_BAR);
        lcd_fill((uint16_t)(k ? e * 8 - 1 : col * 8), 14, 1, 1, T_BAR);
    }
}

void ui_draw_gen_marker(int on) { if (on) pill(29, "G", T_BG, T_ON); else lcd_text(29, 0, " ", T_BAR, T_BAR); }

/* "2.0V" from tenths of a volt */
static char *fmt_dv(char *b, int dv) {
    b[0] = (char)('0' + dv / 10); b[1] = '.'; b[2] = (char)('0' + dv % 10); b[3] = 'V'; b[4] = 0;
    return b;
}

/* millihertz -> "999.001Hz" / "1000.00Hz" / "49868.8Hz" (truncated), padded with spaces to width w */
static char *fmt_hz_mhz(char *b, uint32_t mhz, int w) {
    uint32_t hz = mhz / 1000u, fr = mhz % 1000u;
    int dec = hz < 1000u ? 3 : hz < 10000u ? 2 : 1;
    char t[12];
    int k = 0;
    const char *p = fmt_u(t, hz, 1);
    while (*p) b[k++] = *p++;
    b[k++] = '.';
    if (dec == 2) fr /= 10u; else if (dec == 1) fr /= 100u;
    p = fmt_u(t, fr, dec);
    for (; *p; p++) b[k++] = *p == ' ' ? '0' : *p;
    b[k++] = 'H'; b[k++] = 'z';
    while (k < w) b[k++] = ' ';
    b[k] = 0;
    return b;
}


static int put_str(char *d, int k, const char *p, int max) { while (*p && k < max) d[k++] = *p++; d[k] = 0; return k; }

/* ---- full-width pages: title, rows, a preview strip ---- */
#define PRE_Y 180                        /* preview strip */
#define PRE_H 40

/* Clears only the rows from first_free_row to bottom: everything else is drawn over, so changes do not flicker. */
static void page_open(const char *title, const char *note, int first_free_row, int bottom) {
    lcd_fill(0, 16, LCD_W, 4, T_BAR);
    lcd_fill(0, 28, LCD_W, 3, T_BAR);
    lcd_fill(0, 31, LCD_W, 1, T_ACCENT);
    lcd_text8(0, 20, " ", T_BAR, T_BAR);
    int c = lcd_text8(1, 20, title, T_ACCENT, T_BAR);
    c = lcd_text8(lcd_text8(c, 20, "  ", T_BAR, T_BAR), 20, note, T_MUTED, T_BAR);
    if (c < LCD_W / 8) lcd_fill((uint16_t)(c * 8), 20, (uint16_t)(LCD_W - c * 8), 8, T_BAR);
    if (first_free_row * 16 < bottom) lcd_fill(0, (uint16_t)(first_free_row * 16), LCD_W, (uint16_t)(bottom - first_free_row * 16), T_PAGE);
}

/* One row: label, value from column 13; arrows only where the wheel does something. Drawn without clearing first. */
static void page_row(int row, const char *label, const char *val, int sel, int dim) {
    uint16_t bg = sel ? T_SEL : T_PAGE;
    char b[41];
    int k = 0;
    b[k++] = ' ';
    while (*label && k < 12) b[k++] = *label++;
    while (k < 12) b[k++] = ' ';
    b[k] = 0;
    lcd_text(0, row, b, sel ? T_TEXT : T_MUTED, bg);
    lcd_text(12, row, sel && !dim ? "<" : " ", T_ACCENT, bg);
    lcd_text(13, row, " ", T_TEXT, bg);
    k = 0;
    while (*val && k < 22) b[k++] = *val++;
    int n = k;
    while (k < 26) b[k++] = ' ';
    b[k] = 0;
    lcd_text(14, row, b, dim ? T_MUTED : sel ? T_TRACE : T_TEXT, bg);
    if (sel && !dim) lcd_text(14 + n + 1, row, ">", T_ACCENT, bg);
    lcd_fill(0, (uint16_t)(row * 16), 3, 16, sel ? T_ACCENT : T_PAGE);
}

/* n DAC codes across the strip; loops > 1 repeats them */
static void preview(const uint16_t *tab, uint32_t n, uint32_t loops, uint32_t len, int on) {
    uint32_t span = n * loops;
    int prev = -1;
    for (int x = 0; x < LCD_W; x++) {
        int lo = 4096, hi = -1;
        if (n) {
            uint32_t a = (uint32_t)x * span / LCD_W, e = ((uint32_t)x + 1) * span / LCD_W;
            if (e <= a) e = a + 1;
            for (; a < e; a++) { int v = tab[a % len]; if (v < lo) lo = v; if (v > hi) hi = v; }
        }
        int y0 = PRE_H - 5 - hi * (PRE_H - 10) / 4095, y1 = PRE_H - 5 - lo * (PRE_H - 10) / 4095, last = y1;
        if (n && prev >= 0) { if (prev < y0) y0 = prev; if (prev > y1) y1 = prev; }     /* join the columns */
        prev = lo == hi ? last : -1;
        lcd_window((uint16_t)x, PRE_Y, (uint16_t)x, PRE_Y + PRE_H - 1);
        for (int y = 0; y < PRE_H; y++) {
            uint16_t bg = y == 0 ? T_GRID : T_BG;
            uint16_t c = n ? trace_px(y, y0, y1, bg) : bg;
            if (!on && c != bg) c = c == T_GLOW ? bg : T_AXIS;                           /* grey while the output is off */
            lcd_push(c);
        }
    }
}

void ui_draw_gen(const scope_state_t *s, uint32_t actual_mhz, const uint16_t *tab, uint32_t n, uint32_t m) {
    static const char *labels[GEN_ROWS] = {"Output", "Waveform", "Frequency", "Amplitude", "Offset", "Duty"};
    const gen_cfg_t *g = &s->gen;
    int on = g->on && !s->sig.on, k;
    char v[GEN_ROWS][20], b[16], a[24];
    put_str(v[0], 0, on ? "On" : "Off", 12);
    put_str(v[1], 0, gen_wave_name(g->wave), 12);
    k = put_str(v[2], 0, fmt_si(b, (float)g->freq_hz, "Hz", 1), 12);
    if (g->fine) put_str(v[2], k, " fine", 16);
    fmt_dv(v[3], g->amp_dv);
    fmt_dv(v[4], g->wave == GEN_DC ? g->dc_dv : g->offset_dv);
    k = put_str(v[5], 0, fmt_u(b, g->duty_pct, 1), 12);
    put_str(v[5], k, "%", 12);
    page_open("GENERATOR", s->sig.on ? "now playing: Signals" : "", 2 + GEN_ROWS, PRE_Y);
    for (int i = 0; i < GEN_ROWS; i++)
        page_row(2 + i, labels[i], v[i], i == s->gen_item,
                 (i == 5 && g->wave != GEN_SQUARE) || ((i == 2 || i == 3) && g->wave == GEN_DC));   /* row has no effect */
    lcd_text8(28, 36, "RUN: on/off", T_MUTED, s->gen_item == 0 ? T_SEL : T_PAGE);
    /* what the hardware really produces */
    lcd_text(1, 9, "actual", T_MUTED, T_PAGE);
    lcd_text(14, 9, g->wave == GEN_DC ? "DC level" : fmt_hz_mhz(a, actual_mhz, 14), T_TEXT, T_PAGE);
    if (s->gen_item == 2) lcd_text8(14, 164, "press wheel: fine steps", T_MUTED, T_PAGE);
    preview(tab, m ? n / m : 0, 2, n, on);
}

void ui_draw_sig(const scope_state_t *s, const uint16_t *tab, uint32_t n) {
    const sig_cfg_t *g = &s->sig;
    const char *labels[6] = {"Output", "Signal", sig_opt_label(g->sig), sig_line_label(g->sig), "Level", "Fault"};
    char v[6][24], b[24];
    put_str(v[0], 0, g->on ? "On" : "Off", 20);
    put_str(v[1], 0, sig_name(g->sig), 20);
    put_str(v[2], 0, sig_opt_text(g->sig, g->opt, b), 20);
    put_str(v[3], 0, sig_line_name(g->sig, g->line), 20);
    fmt_dv(v[4], g->level_dv);
    put_str(v[5], 0, sig_fault_name(g->sig, g->fault), 20);
    page_open("SIGNALS", sig_hint(g->sig), 2 + SIG_ROWS, PRE_Y);
    for (int i = 0; i < SIG_ROWS; i++) {
        int row = 2 + i, f = i - 6, sel = i == s->sig_item;
        int dim = (i == 2 && sig_opts(g->sig) < 2) || (i == 3 && sig_lines(g->sig) < 2) ||
                  (i == 5 && !sig_has_fault(g->sig)) || (f >= 0 && !sig_has_field(g->sig, f));   /* nothing to choose */
        if (f < 0) { page_row(row, labels[i], v[i], sel, dim); continue; }
        if (dim) { page_row(row, sig_field_label(g->sig, f), "-", sel, 1); continue; }
        char t[SIG_FIELD_MAX + 1];
        int len = sig_field_text(g, f, t);
        page_row(row, sig_field_label(g->sig, f), t, sel, 1);
        for (int c = 0; c < len; c++) {
            char ch[2] = {t[c], 0};
            int cur = sel && c == s->sig_cur;
            lcd_text(14 + c, row, ch, cur ? T_BG : sel ? T_TRACE : T_TEXT, cur ? T_TRACE : sel ? T_SEL : T_PAGE);
        }
        if (sel) lcd_text8(34, row * 16 + 4, "press>", T_MUTED, T_SEL);
    }
    lcd_text8(28, 36, "RUN: on/off", T_MUTED, s->sig_item == 0 ? T_SEL : T_PAGE);
    uint32_t w = sig_view(g);
    if (w > n) w = n;
    preview(tab, w, 1, n ? n : 1, g->on);
}

void ui_draw_bars(const scope_state_t *s, int uncal) {
    /* what the wheel | Up/Down adjust; padded to 16 columns (cols 12..27); col 28 is a gap, 29 the G marker, 31..33 the USB marker, 35 the uncalibrated mark */
    static const char *ctl_names[] = {"Time | Volts    ", "TrigPos | Offset", "TrigPos | Level ", "Gen Freq | Amp  "};
    char b[16];
    b[0] = ' ';
    const char *q = fmt_si(b + 1, (float)tdiv_ns[s->tdiv] * 1e-9f, "s", 1) - 1;
    for (int c = 0; c < 7; c++) { char ch[2] = {*q ? *q++ : ' ', 0}; lcd_text(c, 0, ch, T_TEXT, T_BAR); }
    pill(7, s->run ? "RUN " : "STOP", T_BG, s->run ? T_ON : T_STOP);
    if (s->ctl == CTL_GEN && s->sig.on) {
        char l[24], t[24];
        int k = put_str(l, 0, sig_name(s->sig.sig), 9);
        k = put_str(l, k, " ", 16);
        k = put_str(l, k, sig_opt_text(s->sig.sig, s->sig.opt, t), 16);
        while (k < 16) l[k++] = ' ';
        l[k] = 0;
        lcd_text(12, 0, l, T_ACCENT, T_BAR);
    } else if (s->ctl == CTL_GEN) {
        char l[24], t[8];
        int k = 0;
        const char *p = "Gen ";
        while (*p) l[k++] = *p++;
        if (s->gen.wave == GEN_DC) p = "DC";
        else p = fmt_si(b, (float)s->gen.freq_hz, "Hz", 1);
        while (*p && k < 11) l[k++] = *p++;                 /* at most 7 characters: "10.1kHz" */
        l[k++] = s->gen.fine && s->gen.wave != GEN_DC ? '~' : ' ';
        p = fmt_dv(t, s->gen.wave == GEN_DC ? s->gen.dc_dv : s->gen.amp_dv);
        while (*p) l[k++] = *p++;
        while (k < 16) l[k++] = ' ';
        l[k] = 0;
        lcd_text(12, 0, l, T_ACCENT, T_BAR);
    } else lcd_text(12, 0, ctl_names[s->ctl], T_ACCENT, T_BAR);
    lcd_text(35, 0, uncal ? "!" : " ", T_BG, uncal ? T_STOP : T_BAR);   /* no factory calibration */

    /* bottom bar line 1 (line 2 belongs to ui_draw_meas) */
    static const char *trig8[] = {"Auto", "Normal", "Single"};
    lcd_fill(0, BAR2_Y, LCD_W, 10, T_BAR);
    lcd_text8(1, BAR2_Y + 1, fmt_si(b, (float)vdiv_mv[s->vdiv] * 1e-3f * (s->probe_x10 ? 10.0f : 1.0f), "V", 1), T_TRACE, T_BAR);
    lcd_text8(9, BAR2_Y + 1, s->coupling_dc ? "DC" : "AC", T_TEXT, T_BAR);
    lcd_text8(13, BAR2_Y + 1, s->probe_x10 ? "x10" : "x1", T_TEXT, T_BAR);
    lcd_text8(19, BAR2_Y + 1, "Trig", T_MUTED, T_BAR);
    lcd_text8(24, BAR2_Y + 1, trig8[s->trig_mode], T_ACCENT, T_BAR);
    lcd_text8(32, BAR2_Y + 1, s->edge ? "Falling" : "Rising", T_ACCENT, T_BAR);
}

/* Bottom bar line 2: the three selected measurements, 13 columns each (12 characters at most). */
void ui_draw_meas(const scope_state_t *s, const meas_t *m) {
    char b[16], t[12], u[20], pad[16];
    float vpc = units_volts_per_code(s->vdiv, s->probe_x10);
    float zero = (float)(ADC_CENTER + s->offset);
    for (int i = 0; i < 3; i++) {
        int kind = s->meas_sel[i], unit, k = 0, n = 0;
        float v;
        const char *p = meas_tag(kind);
        while (*p && k < 6) t[k++] = *p++;
        t[k++] = ' '; t[k] = 0;
        int ok = meas_value(m, kind, vpc, zero, &v, &unit);
        if (!ok) p = "---";
        else if (unit == MEAS_U_PCT) {
            p = fmt_u(b, (uint32_t)(v + 0.5f), 1);
            while (*p) u[n++] = *p++;
            u[n++] = '%'; u[n] = 0; p = u; n = 0;
        } else p = fmt_si(b, v, unit == MEAS_U_HZ ? "Hz" : unit == MEAS_U_S ? "s" : "V", 0);
        for (k = 0; t[k]; k++) { }
        while (*p && n < 12 - k) pad[n++] = *p++;
        while (n < 12 - k) pad[n++] = ' ';       /* overwrite the old value without clearing: no flicker */
        pad[n] = 0;
        int c = lcd_text8(1 + 13 * i, BAR2_Y + 11, t, T_MUTED, T_BAR);
        lcd_text8(c, BAR2_Y + 11, pad, ok ? T_TEXT : T_MUTED, T_BAR);
    }
}

void ui_draw_menu(const scope_state_t *s) {
    static const char *labels[MENU_ITEMS] = {"Coupling", "Probe", "Trigger", "Edge", "Generator",
                                             "Measure 1", "Measure 2", "Measure 3", "Auto off", "Signals"};
    static const char *off_names[AUTO_OFF_NUM] = {"Off", "5 min", "10 min", "30 min"};
    static const char *trig_names[] = {"Auto", "Normal", "Single"};
    const char *vals[MENU_ITEMS] = {
        s->coupling_dc ? "DC" : "AC", s->probe_x10 ? "x10" : "x1",
        trig_names[s->trig_mode], s->edge ? "Falling" : "Rising", s->gen.on && !s->sig.on ? gen_wave_name(s->gen.wave) : "Off",
        meas_name(s->meas_sel[0]), meas_name(s->meas_sel[1]), meas_name(s->meas_sel[2]),
        off_names[s->auto_off < AUTO_OFF_NUM ? s->auto_off : 0], s->sig.on ? sig_name(s->sig.sig) : "Off",
    };
    page_open("SETTINGS", "", 2 + MENU_ITEMS, BAR2_Y);
    for (int i = 0; i < MENU_ITEMS; i++) {
        int page = i == 4 || i == 9;             /* opens a page of its own */
        page_row(2 + i, labels[i], vals[i], i == s->menu_item, page);
        if (page) lcd_text(33, 2 + i, "open >", T_ACCENT, i == s->menu_item ? T_SEL : T_PAGE);
    }
    lcd_text8(1, 204, "up/down: row  wheel: change  MODE: back", T_MUTED, T_PAGE);
}

void ui_draw_batt(int pct) {                     /* the number inside a battery outline */
    char b[8];
    uint16_t col = pct <= 20 ? T_STOP : T_ON;
    lcd_fill(287, 2, 27, 12, col);
    lcd_fill(288, 3, 25, 10, T_BAR);
    lcd_fill(314, 5, 2, 6, col);
    lcd_text8(36, 4, fmt_u(b, (uint32_t)pct, 3), col, T_BAR);
}

void ui_toast(const char *msg) {
    lcd_fill(19 * 8, 0, 14 * 8, 16, T_BAR);
    lcd_text(19, 0, msg, T_BG, T_TRACE);
}

void ui_toast_clear(void) { lcd_fill(19 * 8, 0, 14 * 8, 16, T_BAR); }

void ui_draw_usb(int on) { if (on) pill(31, "USB", T_BG, T_ACCENT); else lcd_text(31, 0, "   ", T_BAR, T_BAR); }

static void kv_line(int row, const char *k, const char *v, uint16_t col) {
    int c = lcd_text(2, row, k, C_GRAY, C_BLACK);
    c = lcd_text(c, row, v, col, C_BLACK);
    lcd_fill(c * 8, row * 16, LCD_W - c * 8, 16, C_BLACK);   /* clear the rest of the row */
}

void ui_draw_logger(uint32_t rate_hz, uint32_t sent, uint32_t dropped, float vmin, float vmax, float vmean,
                    float vdiv_v) {
    char b[16];
    lcd_text(2, 2, "LOGGING -> USB      Run = stop", C_CYAN, C_BLACK);
    kv_line(4, "rate      ", fmt_si(b, (float)rate_hz, "S/s", 0), C_WHITE);
    kv_line(5, "V/div     ", fmt_si(b, vdiv_v, "V", 1), C_YELLOW);
    kv_line(7, "sent      ", fmt_u(b, sent, 1), C_WHITE);
    kv_line(8, "dropped   ", fmt_u(b, dropped, 1), dropped ? C_RED : C_GREEN);
    kv_line(10, "min       ", fmt_si(b, vmin, "V", 0), C_WHITE);
    kv_line(11, "max       ", fmt_si(b, vmax, "V", 0), C_WHITE);
    kv_line(12, "mean      ", fmt_si(b, vmean, "V", 0), C_WHITE);
}
