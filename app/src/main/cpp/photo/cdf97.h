/*
Cohen–Daubechies–Feauveau 9/7 wavelet in floating point, with the weights
that make its coefficients fit the bit-plane coder. Rounds once at the end.

Lifting coefficients from:
Factoring wavelet transforms into lifting steps
by Ingrid Daubechies and Wim Sweldens - 1996

Copyright 2021, 2026 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#include "image.h"

static const float cdf97_A = -1.586134342f, cdf97_B = -0.05298011854f,
	cdf97_C = 0.8829110762f, cdf97_D = 0.4435068522f, cdf97_E = 1.149604398f;

/*
One level along N samples of in to the lowpass half and then the highpass half of out,
with symmetric extension at both ends. The four lifting steps are fused into a single pass:
at sample pair k the first two steps make d1[k] and s1[k] and the last two d2[k - 1] and s2[k - 1],
all in their place in out, so every input is read only once and out is touched while it is still in cache.
The results are the same as from applying the steps one after another.
*/
static inline void cdf97(float *out, const float *in, int N, int SO, int SI, int CH)
{
	const float A = cdf97_A, B = cdf97_B, C = cdf97_C, D = cdf97_D, LO = cdf97_E, HI = 1 / cdf97_E;
	int H = (N + 1) / 2, M = N / 2;
	float *lo = out, *hi = out + H * SO;
	for (int k = 0; k <= H; ++k) {
		// predict odd sample k from its even neighbors
		if (k < M) {
			const float *xe = in + 2 * k * SI, *xo = xe + SI, *xn = k + 1 < H ? xo + SI : xe;
			float *d = hi + k * SO;
			for (int c = 0; c < CH; ++c)
				d[c] = xo[c] + A * (xe[c] + xn[c]);
		}
		// update even sample k from the details around it
		if (k < H) {
			const float *xe = in + 2 * k * SI;
			float *s = lo + k * SO, *dp = hi + (k ? k - 1 : 0) * SO, *dn = hi + (k < M ? k : k - 1) * SO;
			for (int c = 0; c < CH; ++c)
				s[c] = xe[c] + B * (dp[c] + dn[c]);
		}
		int j = k - 1;
		if (j < 0)
			continue;
		// predict again: d2[j] from s1[j] and s1[j + 1]
		if (j < M) {
			float *d = hi + j * SO, *s = lo + j * SO, *sn = j + 1 < H ? s + SO : s;
			for (int c = 0; c < CH; ++c)
				d[c] += C * (s[c] + sn[c]);
		}
		// update again: s2[j] from d2[j - 1] and d2[j], then scale it, d2[j - 1] is not needed anymore
		float *s = lo + j * SO, *dp = hi + (j ? j - 1 : 0) * SO, *dn = hi + (j < M ? j : j - 1) * SO;
		for (int c = 0; c < CH; ++c)
			s[c] = LO * (s[c] + D * (dp[c] + dn[c]));
		if (j) {
			float *d = hi + (j - 1) * SO;
			for (int c = 0; c < CH; ++c)
				d[c] *= HI;
		}
	}
	if (M == H) {
		float *d = hi + (M - 1) * SO;
		for (int c = 0; c < CH; ++c)
			d[c] *= HI;
	}
}

/*
The inverse of cdf97, also in a single pass: at pair k it undoes the second update to s1[k],
the second prediction to d1[k - 1], the first update to x[2 * (k - 1)] and the first prediction to x[2 * (k - 2) + 1].
*/
static inline void icdf97(float *out, const float *in, int N, int SO, int SI, int CH)
{
	const float A = cdf97_A, B = cdf97_B, C = cdf97_C, D = cdf97_D, LO = 1 / cdf97_E, HI = cdf97_E;
	int H = (N + 1) / 2, M = N / 2;
	const float *lo = in, *hi = in + H * SI;
	for (int k = 0; k <= H + 1; ++k) {
		if (k < H) {
			const float *s = lo + k * SI, *dp = hi + (k ? k - 1 : 0) * SI, *dn = hi + (k < M ? k : k - 1) * SI;
			float *x = out + 2 * k * SO;
			for (int c = 0; c < CH; ++c)
				x[c] = LO * s[c] - D * HI * (dp[c] + dn[c]);
		}
		int j = k - 1;
		if (j >= 0 && j < M) {
			const float *d = hi + j * SI;
			float *x = out + (2 * j + 1) * SO, *s = x - SO, *sn = j + 1 < H ? x + SO : s;
			for (int c = 0; c < CH; ++c)
				x[c] = HI * d[c] - C * (s[c] + sn[c]);
		}
		if (j >= 0 && j < H) {
			float *x = out + 2 * j * SO, *dp = out + (j ? 2 * j - 1 : 1) * SO, *dn = out + (j < M ? 2 * j + 1 : 2 * j - 1) * SO;
			for (int c = 0; c < CH; ++c)
				x[c] -= B * (dp[c] + dn[c]);
		}
		j = k - 2;
		if (j >= 0 && j < M) {
			float *x = out + (2 * j + 1) * SO, *xe = x - SO, *xn = j + 1 < H ? x + SO : xe;
			for (int c = 0; c < CH; ++c)
				x[c] -= A * (xe[c] + xn[c]);
		}
	}
}

/*
The levels recursively, each one leaving its four subbands in place, the lowpass top left for the next level.
The rows go from a to b and the columns back from b to a, so a holds the result and no copies are needed.
A constant number of channels lets the compiler unroll the loops along the rows.
*/
static void forward97(float *a, float *b, int N0, int W, int H, int SW, int CH)
{
	for (int j = 0; j < H; ++j) {
		if (CH == 1)
			cdf97(b + SW * j, a + SW * j, W, 1, 1, 1);
		else
			cdf97(b + SW * j, a + SW * j, W, 3, 3, 3);
	}
	cdf97(a, b, H, SW, SW, W * CH);
	int W2 = (W + 1) / 2, H2 = (H + 1) / 2;
	if (W2 >= N0 && H2 >= N0)
		forward97(a, b, N0, W2, H2, SW, CH);
}

static void inverse97(float *a, float *b, int N0, int W, int H, int SW, int CH)
{
	int W2 = (W + 1) / 2, H2 = (H + 1) / 2;
	if (W2 >= N0 && H2 >= N0)
		inverse97(a, b, N0, W2, H2, SW, CH);
	icdf97(b, a, H, SW, SW, W * CH);
	for (int j = 0; j < H; ++j) {
		if (CH == 1)
			icdf97(a + SW * j, b + SW * j, W, 1, 1, 1);
		else
			icdf97(a + SW * j, b + SW * j, W, 3, 3, 3);
	}
}

// to the nearest integer, halfway away from zero, without a branch
static inline int round97(float v)
{
	return (int)(v + __builtin_copysignf(0.5f, v));
}

/*
The norms of what the inverse makes of a coefficient of one, along a single dimension, of each band of each level:
those within E97 of the ends of a band differ from its middle, the others are all the same as the middle.
So each band keeps the first E97, then the middle and then the last E97, or all of them if it is that short.
The norm of a coefficient in two dimensions is the product of those along both.
*/
#define E97 6
#define N97 (2 * E97 + 1)

static inline float norm97(const float *tab, int size, int i)
{
	if (size <= N97 || i < E97)
		return tab[i];
	if (i >= size - E97)
		return tab[i - (size - N97)];
	return tab[E97];
}

// tab[k][band] for L samples over T levels, the finest at zero, with 2 * L floats of scratch
static void norms97(float (*tab)[2][N97], int L, int T, float *scratch)
{
	float *a = scratch, *b = scratch + L;
	int len[17];
	len[0] = L;
	for (int k = 0; k < T; ++k)
		len[k + 1] = (len[k] + 1) / 2;
	for (int k = 0; k < T; ++k) {
		for (int band = 0; band < 2; ++band) {
			int first = band ? len[k + 1] : 0, size = band ? len[k] / 2 : len[k + 1];
			for (int n = 0; n < N97 && n < size; ++n) {
				int i = size <= N97 || n < E97 ? n : n == E97 ? size / 2 : size - N97 + n;
				for (int j = 0; j < L; ++j)
					a[j] = 0;
				a[first + i] = 1;
				for (int j = k; j >= 0; --j) {
					icdf97(b, a, len[j], 1, 1, 1);
					for (int m = 0; m < len[j]; ++m)
						a[m] = b[m];
				}
				float sum = 0;
				for (int j = 0; j < L; ++j)
					sum += a[j] * a[j];
				tab[k][band][n] = __builtin_sqrtf(sum);
			}
		}
	}
}

/*
The bit-plane coder takes a coefficient of level l, counted from the coarsest, to be worth 2^-l of one as large
at the coarsest level, the same for all three subbands of a level, and codes the root image, the lowpass of the
coarsest level, completely. The weight of each coefficient makes that true: its norm, what it is worth after the
inverse, times 2^l, with the root image at l = -1. Coefficients are multiplied by their weight before rounding
and divided by it after decoding. All weights are scaled so an interior HL coefficient of the finest level keeps one.
*/
struct weights97 {
	int T, W, H;
	float x[16][2][N97], y[16][2][N97], scale[17];
};

// of a picture of W by H, with 2 * max(W, H) floats of scratch
static void weights97(struct weights97 *w, int W, int H, int N0, float *scratch)
{
	int T = 1;
	for (int a = W, b = H; (a + 1) / 2 >= N0 && (b + 1) / 2 >= N0; a = (a + 1) / 2, b = (b + 1) / 2)
		++T;
	w->T = T;
	w->W = W;
	w->H = H;
	norms97(w->x, W, T, scratch);
	norms97(w->y, H, T, scratch);
	float unit = 1.f / (norm97(w->x[0][1], W / 2, W / 4) * norm97(w->y[0][0], (H + 1) / 2, H / 4) * (float)(1 << (T - 1)));
	for (int k = 0; k < T; ++k)
		w->scale[k] = (float)(1 << (T - 1 - k)) * unit;
	w->scale[T] = 0.5f * unit;
}

/*
Between the floating point coefficients and the integers of the bit-plane coder, size of them along a band
with norms tab, the others of their row giving g: forward multiplies by the weight and rounds,
back converts and divides by it. Only the ends of a band need a weight each, the middle shares one.
*/
static inline void cell97(int *q, float *f, float g, int CH, int back)
{
	for (int c = 0; c < CH; ++c) {
		if (back)
			f[c] = q[c] * g;
		else
			q[c] = round97(f[c] * g);
	}
}

static inline void band97(int *q, float *f, const float *tab, int size, float g, int CH, int back)
{
	int ends = size <= N97 ? size : E97;
	for (int i = 0; i < ends; ++i)
		cell97(q + CH * i, f + CH * i, back ? 1 / (g * tab[i]) : g * tab[i], CH, back);
	if (ends == size)
		return;
	float m = back ? 1 / (g * tab[E97]) : g * tab[E97];
	for (int i = E97; i < size - E97; ++i)
		cell97(q + CH * i, f + CH * i, m, CH, back);
	for (int i = size - E97; i < size; ++i) {
		float n = tab[i - (size - N97)];
		cell97(q + CH * i, f + CH * i, back ? 1 / (g * n) : g * n, CH, back);
	}
}

/*
The coefficients of the root image and of the coarser levels from level K on, which cover the top left
of the picture with row stride SW and CH channels, rectangle by rectangle: in each subband of a level,
the weight is the product of the norm along the row, that along the column and the scale of the level.
*/
static inline void weigh97(int *q, float *f, const struct weights97 *w, int K, int SW, int CH, int back)
{
	int lw[17], lh[17], T = w->T;
	lw[0] = w->W;
	lh[0] = w->H;
	for (int k = 0; k < T; ++k) {
		lw[k + 1] = (lw[k] + 1) / 2;
		lh[k + 1] = (lh[k] + 1) / 2;
	}
	for (int y = 0; y < lh[T]; ++y) {
		float g = norm97(w->y[T - 1][0], lh[T], y) * w->scale[T];
		band97(q + SW * y, f + SW * y, w->x[T - 1][0], lw[T], g, CH, back);
	}
	for (int k = K; k < T; ++k) {
		int hw = lw[k + 1], hh = lh[k + 1];
		for (int y = 0; y < lh[k]; ++y) {
			int high = y >= hh;
			float g = norm97(w->y[k][high], high ? lh[k] - hh : hh, high ? y - hh : y) * w->scale[k];
			int *qr = q + SW * y;
			float *fr = f + SW * y;
			// the lowpass rows only have highpass columns at this level
			if (high)
				band97(qr, fr, w->x[k][0], hw, g, CH, back);
			band97(qr + CH * hw, fr + CH * hw, w->x[k][1], lw[k] - hw, g, CH, back);
		}
	}
}

/*
From and to the integers of the bit-plane coder, with work for the floating point:
2 * SW * H floats forward, and inverse97_work of them back, where the inverse of only the
coarser levels of a picture of FW by FH takes the weights of the whole and gives its lowpass.
The pixels, and on the way back also the coefficients, have FRACTION bits after the binary point.
Both read all of in before they write to out, so these can be the same.
*/
void forward_transform(int *out, const int *in, float *work, int N0, int W, int H, int SW, int CH)
{
	int n = SW * H;
	float *a = work, *b = work + n;
	struct weights97 w;
	weights97(&w, W, H, N0, b);
	const float unit = 1.f / (1 << FRACTION);
	for (int i = 0; i < n; ++i)
		a[i] = in[i] * unit;
	forward97(a, b, N0, W, H, SW, CH);
	if (CH == 1)
		weigh97(out, a, &w, 0, SW, 1, 0);
	else
		weigh97(out, a, &w, 0, SW, 3, 0);
}

int inverse97_work(int W, int H, int CH, int FW, int FH)
{
	int n = 2 * W * H * CH, m = 2 * (FW > FH ? FW : FH);
	return n > m ? n : m;
}

void inverse_transform(int *out, int *in, float *work, int N0, int W, int H, int SW, int CH, int FW, int FH)
{
	int n = SW * H;
	float *a = work, *b = work + n;
	struct weights97 w;
	weights97(&w, FW, FH, N0, work);
	// the level whose width is that of the coarser levels decoded here
	int K = 0;
	for (int x = FW; x > W; x = (x + 1) / 2)
		++K;
	if (CH == 1)
		weigh97(in, a, &w, K, SW, 1, 1);
	else
		weigh97(in, a, &w, K, SW, 3, 1);
	// only the root image has no levels to undo
	if (K < w.T)
		inverse97(a, b, N0, W, H, SW, CH);
	// the lowpass of each level has a gain of two, which a picture of only the coarser levels has to lose
	float gain = 1.f / (float)(1 << K);
	for (int i = 0; i < n; ++i)
		out[i] = round97(a[i] * gain);
}
