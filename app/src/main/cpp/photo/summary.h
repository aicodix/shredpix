/*
Summaries of blocks of coefficients for skipping work in bit planes

Copyright 2026 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#define BLOCK_SIZE 64

struct summary {
	// largest magnitude of the insignificant coefficients, encoder only
	int peak;
	// number of significant coefficients
	int count;
};

// compute the offsets of the summaries of each level and return their total number
int summary_offsets(int *offsets, int *pixels, int levels)
{
	int total = 0;
	for (int l = 0; l < levels; ++l) {
		offsets[l] = total;
		total += (pixels[l + 1] - pixels[l] + BLOCK_SIZE - 1) / BLOCK_SIZE;
	}
	return total;
}
