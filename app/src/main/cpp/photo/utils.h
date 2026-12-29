/*
Some utils

Copyright 2021 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#include "libc.h"

int valid_size(int width, int height)
{
	int min_len = 8, max_len = 16384, max_pixels = 1 << 25;
	if (width < min_len || height < min_len || width > max_len || height > max_len) {
		message("image size %dx%d not between %dx%d and %dx%d\n", width, height, min_len, min_len, max_len, max_len);
		return 0;
	}
	if (width * height > max_pixels) {
		message("image size %dx%d exceeds %d pixels\n", width, height, max_pixels);
		return 0;
	}
	return 1;
}

int ilog2(int x)
{
	int l = -1;
	for (; x > 0; x /= 2)
		++l;
	return l;
}

int lengths_helper(int *pixels, int *widths, int *heights, int W, int H, int N0)
{
	int level = 0, W2 = (W + 1) / 2, H2 = (H + 1) / 2;
	if (W2 >= N0 && H2 >= N0)
		level = lengths_helper(pixels, widths, heights, W2, H2, N0);
	widths[level] = W2;
	heights[level] = H2;
	pixels[level] = W2 * H2;
	return level + 1;
}

int compute_lengths(int *lengths, int *pixels, int *widths, int *heights, int W, int H, int N0)
{
	int levels = lengths_helper(pixels, widths, heights, W, H, N0);
	widths[levels] = W;
	heights[levels] = H;
	pixels[levels] = W * H;
	for (int l = 0; l <= levels; ++l) {
		int w = 1 << (ilog2(widths[l] - 1) + 1);
		int h = 1 << (ilog2(heights[l] - 1) + 1);
		lengths[l] = w > h ? w : h;
	}
	return levels;
}

