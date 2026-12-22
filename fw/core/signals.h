#pragma once
#include <stdint.h>

/* Example-signal library for the generator output: protocol frames and other test signals, rendered into a
   table of DAC codes that DMA plays in a loop. One output, so buses with several wires are played one wire at
   a time. Pure: no hardware, no libm. */
enum { SIG_UART = 0, SIG_I2C, SIG_SPI, SIG_ONEWIRE, SIG_CAN, SIG_DMX, SIG_IR, SIG_SERVO, SIG_ECG, SIG_NOISE,
       SIG_APRS, SIG_RF, SIG_GPS, SIG_CTCSS, SIG_CUSTOM, SIG_NUM };   /* SIG_CUSTOM: a table sent from a computer */
enum { SIG_F_NONE = 0, SIG_F_NOISE, SIG_F_GLITCH, SIG_F_BAD, SIG_F_NUM };   /* what is wrong with the signal */
enum { I2C_SCL = 0, I2C_SDA };
enum { IR_RX = 0, IR_LED };                        /* receiver output / drive for an infrared LED, with carrier */
enum { IR_NEC = 0, IR_SAMSUNG, IR_RC5 };
enum { RF_1527 = 0, RF_HT12 };
enum { SPI_SCK = 0, SPI_MOSI, SPI_CS };

#define SIG_N_MAX    7920u         /* table length limit */
#define SIG_TEXT_MAX 16
#define SIG_LEVEL_MIN 5            /* high level in 0.1 V */
#define SIG_LEVEL_MAX 31
#define SIG_CALL_MAX 9             /* "SP5ABC-15" */
#define SIG_BLOCK_LEN 52u          /* stored settings block */
#define SIG_FIELD_MAX 18           /* longest editable field */
enum { SIG_FLD_TEXT = 0, SIG_FLD_ID, SIG_FLD_POS, SIG_FLD_NUM };   /* fields edited one character at a time */

typedef struct {
    uint8_t on;                    /* 1: the output plays this signal instead of the generator waveform */
    uint8_t sig;                   /* SIG_* */
    uint8_t opt;                   /* index into the signal's speed / rate list */
    uint8_t line;                  /* which wire of the bus */
    uint8_t level_dv;              /* high level, 0.1 V */
    uint8_t fault;                 /* SIG_F_* */
    char text[SIG_TEXT_MAX + 1];   /* message, space padded; trailing spaces are not sent */
    char call[SIG_CALL_MAX + 1];   /* APRS call sign with SSID, space padded */
    int32_t lat_e4, lon_e4;        /* position in 1/10000 degree, north and east positive */
    uint32_t rf_code;              /* 24 bits (HT12E: the low 12) */
    uint16_t ir_code;              /* address << 8 | command */
} sig_cfg_t;

/* The table is played at 240 MHz / ((psc + 1) * (arr + 1)). */
typedef struct {
    uint16_t n, psc, arr;
    uint16_t every_ms;             /* 0: play the table in a loop; else play it once, again after this time */
} sig_plan_t;

void sig_defaults(sig_cfg_t *c);                  /* off, UART 9600, 3.0 V */
void sig_clamp(sig_cfg_t *c);                     /* force every field into range */
void sig_select(sig_cfg_t *c, int sig);           /* change the signal; speed and line go to its defaults */
/* Render into out[0..max). seq counts the repeats of a signal with every_ms (GPS: seconds). Returns the number of samples, 0 if it does not fit. */
uint32_t sig_build(const sig_cfg_t *c, uint32_t seq, uint16_t *out, uint32_t max, sig_plan_t *p);

const char *sig_name(int sig);
int sig_opts(int sig);                            /* number of speeds */
uint32_t sig_opt_value(int sig, int opt);          /* CTCSS: tenths of a hertz */
/* "9600 bd", "NEC"... into b (at least 24 bytes) */
const char *sig_opt_text(int sig, int opt, char *b);
const char *sig_opt_label(int sig);               /* what the list is: "Speed", "Type"... */
const char *sig_line_label(int sig);
int sig_lines(int sig);                           /* number of wires; 1 = nothing to choose */
const char *sig_line_name(int sig, int line);
/* Editable fields. The text of an unused field is empty. */
int sig_has_field(int sig, int fld);
const char *sig_field_label(int sig, int fld);
int sig_field_text(const sig_cfg_t *c, int fld, char *b);      /* b[SIG_FIELD_MAX + 1]; returns the length */
int sig_field_next(const sig_cfg_t *c, int fld, int cur);      /* next character that can be changed */
void sig_field_edit(sig_cfg_t *c, int fld, int cur, int d);
int sig_has_fault(int sig);
const char *sig_fault_name(int sig, int fault);
uint32_t sig_view(const sig_cfg_t *c);            /* how many samples from the start make a readable preview */
const char *sig_hint(int sig);                    /* one line on what is played, at most 28 characters */

void sig_pack(uint8_t *out, const sig_cfg_t *c);         /* out[SIG_BLOCK_LEN] */
int sig_unpack(const uint8_t *in, sig_cfg_t *c);         /* 1 = accepted; 0 = *c unchanged */
