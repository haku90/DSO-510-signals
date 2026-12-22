#pragma once
#include <stdint.h>

/* Example-signal library for the generator output: protocol frames and other test signals, rendered into a
   table of DAC codes that DMA plays in a loop. One output, so buses with several wires are played one wire at
   a time. Pure: no hardware, no libm. */
enum { SIG_UART = 0, SIG_I2C, SIG_SPI, SIG_ONEWIRE, SIG_CAN, SIG_DMX, SIG_IR, SIG_SERVO, SIG_ECG, SIG_NOISE, SIG_NUM };
enum { SIG_F_NONE = 0, SIG_F_NOISE, SIG_F_GLITCH, SIG_F_BAD, SIG_F_NUM };   /* what is wrong with the signal */
enum { I2C_SCL = 0, I2C_SDA };
enum { SPI_SCK = 0, SPI_MOSI, SPI_CS };

#define SIG_N_MAX    4096u         /* table length limit */
#define SIG_TEXT_MAX 16
#define SIG_LEVEL_MIN 5            /* high level in 0.1 V */
#define SIG_LEVEL_MAX 31
#define SIG_BLOCK_LEN 28u          /* stored settings block */

typedef struct {
    uint8_t on;                    /* 1: the output plays this signal instead of the generator waveform */
    uint8_t sig;                   /* SIG_* */
    uint8_t opt;                   /* index into the signal's speed / rate list */
    uint8_t line;                  /* which wire of the bus */
    uint8_t level_dv;              /* high level, 0.1 V */
    uint8_t fault;                 /* SIG_F_* */
    char text[SIG_TEXT_MAX + 1];   /* message, space padded; trailing spaces are not sent */
} sig_cfg_t;

/* The table is played at 240 MHz / ((psc + 1) * (arr + 1)). */
typedef struct { uint16_t n, psc, arr; } sig_plan_t;

void sig_defaults(sig_cfg_t *c);                  /* off, UART 9600, 3.0 V */
void sig_clamp(sig_cfg_t *c);                     /* force every field into range */
void sig_select(sig_cfg_t *c, int sig);           /* change the signal; speed and line go to its defaults */
/* Render into out[0..max). Returns the number of samples, 0 if it does not fit. */
uint32_t sig_build(const sig_cfg_t *c, uint16_t *out, uint32_t max, sig_plan_t *p);

const char *sig_name(int sig);
int sig_opts(int sig);                            /* number of speeds */
uint32_t sig_opt_value(int sig, int opt);
const char *sig_opt_unit(int sig);
int sig_lines(int sig);                           /* number of wires; 1 = nothing to choose */
const char *sig_line_name(int sig, int line);
int sig_has_text(int sig);
int sig_has_fault(int sig);
const char *sig_fault_name(int sig, int fault);
const char *sig_hint(int sig);                    /* one line on what is played, at most 28 characters */

void sig_pack(uint8_t *out, const sig_cfg_t *c);         /* out[SIG_BLOCK_LEN] */
int sig_unpack(const uint8_t *in, sig_cfg_t *c);         /* 1 = accepted; 0 = *c unchanged */
