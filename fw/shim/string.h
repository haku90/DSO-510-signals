#pragma once
/* For arm-none-eabi-gcc builds that ship without a C library (Homebrew's). The functions are in common/startup.c
   and FatFs. A toolchain with newlib works with this header as well. */
#include <stddef.h>
void *memcpy(void *restrict d, const void *restrict s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
char *strchr(const char *s, int c);
