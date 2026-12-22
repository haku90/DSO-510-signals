/* Runs the scope's real USB command code (fw/app/stream.c) on the PC: bytes from stdin are what the computer sends,
   stdout gets what the scope answers, stderr one line per hook call. tools/tests/test_studio.py drives it with
   what tools/studio.py sends. */
#include <stdio.h>
#include <string.h>
#include "stream.h"
#include "signals.h"
#include "stream_proto.h"

static uint8_t in[1 << 20], txmem[1 << 20];
static uint32_t in_n, in_pos, now;
static bytefifo_t tx;
static uint16_t wave[SIG_N_MAX];
static uint32_t wave_n, wave_rate;
static sig_cfg_t sig;

int usbd_cdc_open(void) { return 1; }
int usbd_configured(void) { return 1; }
bytefifo_t *usbd_cdc_txfifo(void) { return &tx; }
uint32_t usbd_cdc_read(uint8_t *p, uint32_t max) { uint32_t n = 0; while (n < max && in_pos < in_n) p[n++] = in[in_pos++]; return n; }
void usbd_cdc_kick(void) {}
uint32_t millis(void) { return now; }

static int log_start(uint32_t r) { (void)r; return -1; }
static void log_stop(void) {}
static int sig_set(const uint8_t *b) {
    if (!sig_unpack(b, &sig)) { fprintf(stderr, "sig_set refused\n"); return -1; }
    char t[SIG_FIELD_MAX + 1];
    fprintf(stderr, "sig_set on=%d sig=%d opt=%d line=%d level=%d fault=%d", sig.on, sig.sig, sig.opt, sig.line, sig.level_dv, sig.fault);
    for (int f = 0; f < SIG_FLD_NUM; f++) { sig_field_text(&sig, f, t); fprintf(stderr, " f%d=[%s]", f, t); }
    fprintf(stderr, " lat=%d lon=%d rf=%06X ir=%04X\n", (int)sig.lat_e4, (int)sig.lon_e4, (unsigned)sig.rf_code, sig.ir_code);
    return 0;
}
static uint16_t *wave_begin(uint32_t n, uint32_t r) {
    if (n < 2 || n > SIG_N_MAX || r < 1 || r > 1000000u) { fprintf(stderr, "wave_begin refused n=%u rate=%u\n", n, r); return 0; }
    wave_n = n; wave_rate = r; return wave;
}
static void wave_end(int ok) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < wave_n; i++) sum = sum * 31u + wave[i];
    fprintf(stderr, "wave_end ok=%d n=%u rate=%u first=%u last=%u hash=%u\n", ok, wave_n, wave_rate, wave[0], wave[wave_n - 1], sum);
}
static int gen_set(const uint32_t *a) {
    fprintf(stderr, "gen_set %u %u %u %u %u %u %u\n", a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    return a[1] > 8 ? -1 : 0;
}
static int scope_set(const uint32_t *a) { fprintf(stderr, "scope_set %u %u %u\n", a[0], a[1], a[2]); return a[0] > 18 ? -1 : 0; }
static void state(uint8_t *o) { sig_pack(o, &sig); memset(o + SIG_BLOCK_LEN, 0, SP_STATE_LEN - SIG_BLOCK_LEN); o[SIG_BLOCK_LEN + 3] = 50; }

int main(void) {
    static const stream_hooks_t h = {log_start, log_stop, sig_set, wave_begin, wave_end, gen_set, state, scope_set};
    in_n = (uint32_t)fread(in, 1, sizeof in, stdin);
    bf_init(&tx, txmem, sizeof txmem);
    sig_defaults(&sig);
    stream_init(&h);
    for (int i = 0; i < 200000 && (in_pos < in_n || i < 10); i++) { stream_poll(); now += 1; }
    for (int i = 0; i < 4000; i++) { stream_poll(); now += 1; }            /* replies, and the 3 s timeout of a cut-off upload */
    static uint8_t out[1 << 20];
    uint32_t n = bf_read(&tx, out, sizeof out);
    fwrite(out, 1, n, stdout);
    return 0;
}
