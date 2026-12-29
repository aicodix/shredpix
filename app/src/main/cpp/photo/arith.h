/*
Adaptive binary arithmetic coding

Copyright 2026 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#include "bytes.h"

#define CONTEXT_LIMIT 64

struct context {
	// probability of a zero bit
	unsigned short prob;
	unsigned short count;
};

struct arith_writer {
	struct bytes_writer *bytes;
	unsigned long long low;
	unsigned range;
	int cache, pending;
};

struct arith_reader {
	struct bytes_reader *bytes;
	unsigned code, range;
	// the most that the missing bytes after the end of the data could add to code
	unsigned unknown;
};

void init_contexts(struct context *ctx, int num)
{
	for (int i = 0; i < num; ++i)
		ctx[i] = (struct context) { 32768, 1 };
}

static inline void update_context(struct context *ctx, int bit)
{
	int step = ((bit ? 0 : 65536) - ctx->prob) * 2 / (2 * ctx->count + 1);
	int prob = ctx->prob + step;
	ctx->prob = prob < 32 ? 32 : prob > 65504 ? 65504 : prob;
	if (ctx->count < CONTEXT_LIMIT)
		++ctx->count;
}

void arith_writer_begin(struct arith_writer *ac, struct bytes_writer *bytes)
{
	*ac = (struct arith_writer) { bytes, 0, 0xffffffff, -1, 0 };
}

static int arith_shift(struct arith_writer *ac)
{
	if (ac->low < 0xff000000 || ac->low >> 32) {
		int carry = ac->low >> 32;
		int ret = 0;
		if (ac->cache >= 0)
			ret = put_byte(ac->bytes, (ac->cache + carry) & 255);
		for (; !ret && ac->pending; --ac->pending)
			ret = put_byte(ac->bytes, (255 + carry) & 255);
		if (ret)
			return ret;
		ac->cache = (ac->low >> 24) & 255;
	} else {
		++ac->pending;
	}
	ac->low = (ac->low & 0xffffff) << 8;
	return 0;
}

static inline int arith_put(struct arith_writer *ac, struct context *ctx, int bit)
{
	unsigned split = (ac->range >> 16) * ctx->prob;
	if (bit) {
		ac->low += split;
		ac->range -= split;
	} else {
		ac->range = split;
	}
	update_context(ctx, bit);
	while (ac->range < 1 << 24) {
		ac->range <<= 8;
		int ret = arith_shift(ac);
		if (ret)
			return ret;
	}
	return 0;
}

int arith_flush(struct arith_writer *ac)
{
	for (int i = 0; i < 5; ++i) {
		int ret = arith_shift(ac);
		if (ret)
			return ret;
	}
	return 0;
}

static inline void arith_fill(struct arith_reader *ac)
{
	int byte = 0, unknown = 255;
	if (ac->bytes->pos < ac->bytes->size) {
		byte = ac->bytes->data[ac->bytes->pos++];
		unknown = 0;
	}
	ac->code = (ac->code << 8) | byte;
	ac->unknown = (ac->unknown << 8) | unknown;
}

void arith_reader_begin(struct arith_reader *ac, struct bytes_reader *bytes)
{
	*ac = (struct arith_reader) { bytes, 0, 0xffffffff, 0 };
	for (int i = 0; i < 4; ++i)
		arith_fill(ac);
}

// return the bit or -1 if it depends on bytes after the end of the data
static inline int arith_get(struct arith_reader *ac, struct context *ctx)
{
	unsigned split = (ac->range >> 16) * ctx->prob;
	int bit = ac->code >= split;
	if (bit) {
		ac->code -= split;
		ac->range -= split;
	} else {
		if (ac->unknown >= split - ac->code)
			return -1;
		ac->range = split;
	}
	update_context(ctx, bit);
	while (ac->range < 1 << 24) {
		ac->range <<= 8;
		arith_fill(ac);
	}
	return bit;
}
