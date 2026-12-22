#include "control.h"

const uint8_t auto_off_min[AUTO_OFF_NUM] = {0, 5, 10, 30};

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void state_defaults(scope_state_t *s) {
    s->tdiv = TDIV_1MS; s->vdiv = 6; s->offset = 0;
    s->trig_level = 128; s->trig_pos = PLOT_COLS / 2;
    s->trig_mode = TRIG_AUTO; s->edge = 0; s->coupling_dc = 1; s->probe_x10 = 0;
    s->run = 1; s->ctl = CTL_TIME_VOLT; s->menu_open = 0; s->menu_item = 0;
    s->meas_sel[0] = MEAS_FREQ; s->meas_sel[1] = MEAS_DUTY_P; s->meas_sel[2] = MEAS_VPP; s->auto_off = 2;
    gen_defaults(&s->gen); s->gen_open = 0; s->gen_item = 0;
    sig_defaults(&s->sig); s->sig_open = 0; s->sig_item = 0; s->sig_cur = 0;
}

static uint32_t gen_key(scope_state_t *s, int k, int t, int tap) {
    gen_cfg_t *g = &s->gen;
    if (k == KEY_MODE && (t == KEV_SHORT || t == KEV_LONG)) { s->gen_open = 0; return CHG_SCREEN; }
    if (k == KEY_UP && tap) { s->gen_item = (uint8_t)((s->gen_item + GEN_ROWS - 1) % GEN_ROWS); return CHG_GENPAGE; }
    if (k == KEY_DOWN && tap) { s->gen_item = (uint8_t)((s->gen_item + 1) % GEN_ROWS); return CHG_GENPAGE; }
    if ((k == KEY_RUN && t == KEV_SHORT) || (s->gen_item == 0 && (k == KEY_WHEEL_L || k == KEY_WHEEL_R) && tap)) {
        g->on = s->sig.on || !g->on;               /* while a signal plays, the generator counts as off */
        s->sig.on = 0;
        return CHG_GEN | CHG_GENPAGE | CHG_BARS;
    }
    if (k == KEY_WHEEL_PRESS && t == KEV_SHORT && s->gen_item == 2) { g->fine ^= 1; return CHG_GENPAGE | CHG_BARS; }
    if ((k == KEY_WHEEL_L || k == KEY_WHEEL_R) && tap) {
        int d = k == KEY_WHEEL_R ? 1 : -1;
        gen_cfg_t old = *g;
        switch (s->gen_item) {
        case 1: g->wave = (uint8_t)((g->wave + GEN_NUM_WAVES + d) % GEN_NUM_WAVES); break;
        case 2: g->freq_hz = gen_freq_step(g->freq_hz, d, g->fine); break;
        case 3: g->amp_dv = (uint8_t)clampi(g->amp_dv + d, 1, GEN_AMP_MAX_DV); break;
        case 4:
            if (g->wave == GEN_DC) g->dc_dv = (uint8_t)clampi(g->dc_dv + d, 0, GEN_OFF_MAX_DV);
            else g->offset_dv = (uint8_t)clampi(g->offset_dv + d, 0, GEN_OFF_MAX_DV);
            break;
        default: g->duty_pct = (uint8_t)clampi(g->duty_pct + d, 1, 99); break;
        }
        gen_clamp(g);
        if (g->on == old.on && g->wave == old.wave && g->fine == old.fine && g->duty_pct == old.duty_pct &&
            g->amp_dv == old.amp_dv && g->offset_dv == old.offset_dv && g->dc_dv == old.dc_dv && g->freq_hz == old.freq_hz) return 0;
        s->sig.on = 0;                             /* last one touched drives the output */
        return CHG_GEN | CHG_GENPAGE | CHG_BARS;
    }
    return 0;
}

static uint8_t cyc(uint8_t v, int d, int n) { return (uint8_t)((v + n + d) % n); }

/* Signal page. The wheel changes the selected row; pressing it on a text field moves the cursor. */
static uint32_t sig_key(scope_state_t *s, int k, int t, int tap) {
    sig_cfg_t *g = &s->sig;
    if (k == KEY_MODE && (t == KEV_SHORT || t == KEV_LONG)) { s->sig_open = 0; return CHG_SCREEN; }
    if (k == KEY_UP && tap) { s->sig_item = cyc(s->sig_item, -1, SIG_ROWS); s->sig_cur = 0; return CHG_GENPAGE; }
    if (k == KEY_DOWN && tap) { s->sig_item = cyc(s->sig_item, 1, SIG_ROWS); s->sig_cur = 0; return CHG_GENPAGE; }
    if (k == KEY_RUN && t == KEV_SHORT) { g->on ^= 1; return CHG_GEN | CHG_GENPAGE | CHG_BARS; }
    if (k == KEY_WHEEL_PRESS && t == KEV_SHORT && s->sig_item >= 6 && sig_has_field(g->sig, s->sig_item - 6)) {
        s->sig_cur = (uint8_t)sig_field_next(g, s->sig_item - 6, s->sig_cur); return CHG_GENPAGE;
    }
    if ((k == KEY_WHEEL_L || k == KEY_WHEEL_R) && tap) {
        int d = k == KEY_WHEEL_R ? 1 : -1;
        switch (s->sig_item) {
        case 0: g->on ^= 1; break;
        case 1: sig_select(g, cyc(g->sig, d, SIG_NUM)); break;
        case 2: if (sig_opts(g->sig) < 2) return 0;
                g->opt = cyc(g->opt, d, sig_opts(g->sig)); break;
        case 3: if (sig_lines(g->sig) < 2) return 0;
                g->line = cyc(g->line, d, sig_lines(g->sig)); break;
        case 4: {
            int l = clampi(g->level_dv + d, SIG_LEVEL_MIN, SIG_LEVEL_MAX);
            if (l == g->level_dv) return 0;
            g->level_dv = (uint8_t)l; break;
        }
        case 5: if (!sig_has_fault(g->sig)) return 0;
                g->fault = cyc(g->fault, d, SIG_F_NUM); break;
        default:
            if (!sig_has_field(g->sig, s->sig_item - 6)) return 0;
            sig_field_edit(g, s->sig_item - 6, s->sig_cur, d); break;
        }
        return CHG_GEN | CHG_GENPAGE | CHG_BARS;
    }
    return 0;
}

static uint32_t menu_key(scope_state_t *s, int k, int t, int tap) {
    if (s->menu_item == 4 && ((k == KEY_WHEEL_PRESS && t == KEV_SHORT) ||
                              ((k == KEY_WHEEL_L || k == KEY_WHEEL_R) && tap))) {
        s->menu_open = 0; s->gen_open = 1; s->gen_item = 0;
        return CHG_SCREEN;
    }
    if (s->menu_item == 9 && ((k == KEY_WHEEL_PRESS && t == KEV_SHORT) ||
                              ((k == KEY_WHEEL_L || k == KEY_WHEEL_R) && tap))) {
        s->menu_open = 0; s->sig_open = 1; s->sig_item = 0;
        return CHG_SCREEN;
    }
    if ((k == KEY_MODE || k == KEY_WHEEL_PRESS) && t == KEV_SHORT) { s->menu_open = 0; return CHG_SCREEN; }
    if (k == KEY_UP && tap) { s->menu_item = (uint8_t)((s->menu_item + MENU_ITEMS - 1) % MENU_ITEMS); return CHG_MENU; }
    if (k == KEY_DOWN && tap) { s->menu_item = (uint8_t)((s->menu_item + 1) % MENU_ITEMS); return CHG_MENU; }
    if ((k == KEY_WHEEL_L || k == KEY_WHEEL_R) && tap) {
        int d = k == KEY_WHEEL_R ? 1 : -1;
        switch (s->menu_item) {
        case 0: s->coupling_dc ^= 1; return CHG_MENU | CHG_FE | CHG_BARS;
        case 1: s->probe_x10 ^= 1; return CHG_MENU | CHG_BARS;
        case 2: s->trig_mode = (uint8_t)((s->trig_mode + 3 + d) % 3); return CHG_MENU | CHG_BARS | CHG_TRIG;
        case 3: s->edge ^= 1; return CHG_MENU | CHG_BARS | CHG_TRIG;
        case 5: case 6: case 7: {
            uint8_t *m = &s->meas_sel[s->menu_item - 5];
            *m = (uint8_t)((*m + MEAS_NUM + d) % MEAS_NUM);
            return CHG_MENU | CHG_MEAS;
        }
        case 8: s->auto_off = (uint8_t)((s->auto_off + AUTO_OFF_NUM + d) % AUTO_OFF_NUM); return CHG_MENU;
        }
    }
    return 0;
}

uint32_t control_handle(scope_state_t *s, kev_t ev) {
    int k = ev.key, t = ev.type, tap = (t == KEV_SHORT || t == KEV_REPEAT);
    if (k == KEY_POWER) return t == KEV_LONG ? ACT_POWEROFF : 0;
    if (s->gen_open) return gen_key(s, k, t, tap);
    if (s->sig_open) return sig_key(s, k, t, tap);
    if (k == KEY_MODE && t == KEV_LONG) { s->menu_open ^= 1; s->menu_item = 0; return CHG_SCREEN; }
    if (s->menu_open) return menu_key(s, k, t, tap);
    if (k == KEY_MODE && t == KEV_SHORT) { s->ctl = (uint8_t)((s->ctl + 1) % CTL_NUM); return CHG_BARS; }
    if (k == KEY_RUN && t == KEV_SHORT) { s->run ^= 1; return CHG_RUN | CHG_BARS; }
    if (k == KEY_RUN && t == KEV_LONG) return ACT_SAVE;
    if (k == KEY_AUTO && t == KEV_SHORT) return ACT_AUTOSET;
    if (k == KEY_AUTO && t == KEV_LONG) return ACT_AUTOZERO;
    if (!tap) return 0;
    int h = k == KEY_WHEEL_R ? 1 : k == KEY_WHEEL_L ? -1 : 0;
    int v = k == KEY_UP ? 1 : k == KEY_DOWN ? -1 : 0;
    if (s->ctl == CTL_GEN) {
        gen_cfg_t *g = &s->gen;
        if (s->sig.on) {                           /* wheel: speed, Up/Down: which signal */
            if (h && sig_opts(s->sig.sig) > 1) { s->sig.opt = cyc(s->sig.opt, h, sig_opts(s->sig.sig)); return CHG_GEN | CHG_BARS; }
            if (v) { sig_select(&s->sig, cyc(s->sig.sig, -v, SIG_NUM)); return CHG_GEN | CHG_BARS; }
            return 0;
        }
        if (g->wave == GEN_DC && (h || k == KEY_WHEEL_PRESS)) return 0;   /* no frequency on DC */
        if (k == KEY_WHEEL_PRESS && t == KEV_SHORT) { g->fine ^= 1; return CHG_BARS; }
        if (h) {
            uint32_t f = gen_freq_step(g->freq_hz, h, g->fine);
            if (f == g->freq_hz) return 0;
            g->freq_hz = f; return CHG_GEN | CHG_BARS;
        }
        if (v && g->wave == GEN_DC) {
            int l = clampi(g->dc_dv + v, 0, GEN_OFF_MAX_DV);
            if (l == g->dc_dv) return 0;
            g->dc_dv = (uint8_t)l; return CHG_GEN | CHG_BARS;
        }
        if (v) {
            int a = clampi(g->amp_dv + v, 1, GEN_AMP_MAX_DV);
            if (a == g->amp_dv) return 0;
            g->amp_dv = (uint8_t)a; gen_clamp(g); return CHG_GEN | CHG_BARS;
        }
        return 0;
    }
    if (s->ctl == CTL_TIME_VOLT) {
        if (h) {
            int n = clampi(s->tdiv + h, 0, NUM_TDIV - 1);
            if (n == s->tdiv) return 0;
            s->tdiv = (int8_t)n; return CHG_TIME | CHG_BARS;
        }
        if (v) {
            int n = clampi(s->vdiv - v, 0, NUM_VDIV - 1);
            if (n == s->vdiv) return 0;
            /* keep the trigger level at the same voltage on the new scale */
            int zero = ADC_CENTER + s->offset;
            int32_t rel = (int32_t)(s->trig_level - zero) * vdiv_mv[s->vdiv];
            int32_t m = vdiv_mv[n];
            s->trig_level = (int16_t)clampi(zero + (int)((rel >= 0 ? rel + m / 2 : rel - m / 2) / m), 0, 255);
            s->vdiv = (int8_t)n; return CHG_FE | CHG_BARS | CHG_TRIG;
        }
        return 0;
    }
    if (h) { s->trig_pos = (int16_t)clampi(s->trig_pos + 10 * h, 0, PLOT_COLS - 1); return CHG_TRIG; }
    if (v && s->ctl == CTL_POS_OFFSET) {
        int n = clampi(s->offset + 5 * v, -100, 100), d = n - s->offset;
        if (!d) return 0;
        s->offset = (int16_t)n;
        s->trig_level = (int16_t)clampi(s->trig_level + d, 0, 255);   /* level moves with the trace */
        return CHG_FE | CHG_TRIG;
    }
    if (v && s->ctl == CTL_POS_LEVEL) { s->trig_level = (int16_t)clampi(s->trig_level + 2 * v, 0, 255); return CHG_TRIG; }
    return 0;
}
