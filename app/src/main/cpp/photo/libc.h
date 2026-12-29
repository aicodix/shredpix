/*
The few parts of the C library needed by the codec

Copyright 2026 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#ifdef __wasm__
#include <stddef.h>

void *malloc(size_t size);
void *calloc(size_t num, size_t size);
void *realloc(void *ptr, size_t size);
void free(void *ptr);
void *memcpy(void *dst, const void *src, size_t num);
int abs(int x);

#define assert(x) ((void)0)

static inline void message(const char *format, ...)
{
	(void)format;
}
#else
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

#define message(...) fprintf(stderr, __VA_ARGS__)
#endif
