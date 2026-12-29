/*
Contexts of coefficients: what is already known about those around them

Copyright 2026 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#include "arith.h"
#include "hilbert.h"
#include "summary.h"

// state of a coefficient: sum over the significant ones around it,
// sides count two and corners one, so there are at most twelve
#define STATE_AROUND 15
#define STATE_PARENT 16
#define STATE_SIG 32
#define STATE_NEG 64

/*
Each bit plane is coded in four passes over all levels, those worth the most per bit first,
so a cut within a plane misses the least important bits everywhere instead of all bits somewhere:
insignificant coefficients with at least a side or two corners around them significant,
then those with anything known around them or a significant parent,
then one more bit of those significant since an earlier plane
and then all the rest, the only pass to look at blocks without significant coefficients.
*/
enum { PASS_LIKELY, PASS_MAYBE, PASS_REFINE, PASS_REST, PASSES };

struct model {
	struct context sig[7 * 32], sgn[4 * 9], ref[3], blk[2 * 9];
	unsigned char *state[3];
	// where the coefficients are in state
	int *pos;
	int stride, width, height;
};

// same order as linearization
static void model_positions(int *pos, int *pixels, int *widths, int *heights, int *lengths, int levels)
{
	int stride = widths[levels] + 2;
	for (int l = 0; l < levels; ++l) {
		int *out = pos + pixels[l];
		struct hilbert_walk walk;
		hilbert_begin(&walk, lengths[l + 1], widths[l], heights[l], widths[l + 1], heights[l + 1]);
		struct hilbert_frame *t = &walk.tile;
		while (hilbert_tile(&walk)) {
			int off = stride * (t->oy + 1) + t->ox + 1;
			int dx = t->a + stride * t->c, dy = t->b + stride * t->d;
			for (int i = 0; i < walk.count; ++i)
				if (!walk.clip || !hilbert_clip(&walk, i))
					*out++ = off + dx * walk.tx[i] + dy * walk.ty[i];
		}
	}
}

int model_begin(struct model *m, int *pixels, int *widths, int *heights, int *lengths, int levels, int channels)
{
	m->width = widths[levels];
	m->height = heights[levels];
	m->stride = m->width + 2;
	size_t size = (size_t)m->stride * (m->height + 2);
	m->pos = malloc(sizeof(int) * m->width * m->height);
	m->state[0] = calloc(channels, size);
	if (!m->pos || !m->state[0])
		return -1;
	for (int c = 1; c < channels; ++c)
		m->state[c] = m->state[0] + c * size;
	model_positions(m->pos, pixels, widths, heights, lengths, levels);
	init_contexts(m->sig, 7 * 32);
	init_contexts(m->sgn, 4 * 9);
	init_contexts(m->ref, 3);
	init_contexts(m->blk, 2 * 9);
	return 0;
}

void model_end(struct model *m)
{
	free(m->pos);
	free(m->state[0]);
}

// is it the turn of an insignificant coefficient?
static inline int in_pass(struct model *m, int chan, int pos, int pass)
{
	int state = m->state[chan][pos];
	if (pass == PASS_LIKELY)
		return (state & STATE_AROUND) >= 2;
	if (pass == PASS_MAYBE)
		return state & (STATE_AROUND | STATE_PARENT);
	return 1;
}

// does a block without significant coefficients get its first one?
static inline struct context *blk_context(struct model *m, int chan, struct summary *sum, int b, int last)
{
	int prev = b ? 1 + !!sum[b - 1].count : 0;
	int next = last ? 0 : 1 + !!sum[b + 1].count;
	return m->blk + 9 * !!chan + 3 * prev + next;
}

// chroma also looks at the luma and the other chroma at the same place
static inline struct context *sig_context(struct model *m, int chan, int pos)
{
	int c = chan;
	if (chan)
		c = 1 + !!(m->state[0][pos] & STATE_SIG);
	if (chan == 2)
		c += 2 + 2 * !!(m->state[1][pos] & STATE_SIG);
	return m->sig + 32 * c + (m->state[chan][pos] & (STATE_AROUND | STATE_PARENT));
}

static inline int state_sign(int s)
{
	return s & STATE_SIG ? s & STATE_NEG ? -1 : 1 : 0;
}

static inline struct context *sgn_context(struct model *m, int chan, int pos, int inner_width, int inner_height)
{
	unsigned char *s = m->state[chan] + pos;
	int h = state_sign(s[-1]) + state_sign(s[1]);
	int v = state_sign(s[-m->stride]) + state_sign(s[m->stride]);
	h = (h > 0) - (h < 0);
	v = (v > 0) - (v < 0);
	int sub = (pos % m->stride > inner_width) + 2 * (pos / m->stride > inner_height);
	return m->sgn + 9 * sub + 3 * h + v + 4;
}

static inline struct context *ref_context(struct model *m, int mag, int plane)
{
	mag >>= plane + 1;
	return m->ref + (mag < 3 ? mag : 3) - 1;
}

// tell those around and the four children
static void model_significant(struct model *m, int chan, int pos, int neg)
{
	int stride = m->stride;
	unsigned char *s = m->state[chan] + pos;
	*s |= STATE_SIG | (neg ? STATE_NEG : 0);
	s[-1] += 2;
	s[1] += 2;
	s[-stride] += 2;
	s[stride] += 2;
	s[-stride - 1] += 1;
	s[-stride + 1] += 1;
	s[stride - 1] += 1;
	s[stride + 1] += 1;
	int x = 2 * (pos % stride - 1), y = 2 * (pos / stride - 1);
	for (int j = y; j < y + 2 && j < m->height; ++j)
		for (int i = x; i < x + 2 && i < m->width; ++i)
			m->state[chan][stride * (j + 1) + i + 1] |= STATE_PARENT;
}
