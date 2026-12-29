/*
Encoder for lossy photo compression based on the discrete wavelet transformation

Copyright 2021 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#include <limits.h>
#include "hilbert.h"
#include "cdf97.h"
#include "utils.h"
#include "image.h"
#include "bits.h"
#include "bytes.h"
#include "summary.h"
#include "model.h"

static inline void linearize_level(int *output, int *input, int width, int total, int n, int inner_width, int inner_height, int level_width, int level_height, int channels)
{
	struct hilbert_walk walk;
	hilbert_begin(&walk, n, inner_width, inner_height, level_width, level_height);
	struct hilbert_frame *t = &walk.tile;
	while (hilbert_tile(&walk)) {
		int *in = input + channels * (width * t->oy + t->ox);
		int dx = channels * (t->a + width * t->c), dy = channels * (t->b + width * t->d);
		for (int i = 0; i < walk.count; ++i) {
			if (walk.clip && hilbert_clip(&walk, i))
				continue;
			int *p = in + dx * walk.tx[i] + dy * walk.ty[i];
			for (int chan = 0; chan < channels; ++chan)
				output[chan * total] = p[chan];
			++output;
		}
	}
}

void linearization(int *output, int *input, int *widths, int *heights, int *lengths, int levels, int channels)
{
	int width = widths[levels];
	int height = heights[levels];
	int total = width * height;
	for (int y = 0; y < heights[0]; ++y) {
		for (int x = 0; x < widths[0]; ++x) {
			for (int chan = 0; chan < channels; ++chan) {
				int v = input[channels * (width * y + x) + chan];
				output[chan * total] = v;
			}
			++output;
		}
	}
	for (int l = 0; l < levels; ++l) {
		// constant number of channels lets the compiler unroll the inner loop
		if (channels == 1)
			linearize_level(output, input, width, total, lengths[l + 1], widths[l], heights[l], widths[l + 1], heights[l + 1], 1);
		else
			linearize_level(output, input, width, total, lengths[l + 1], widths[l], heights[l], widths[l + 1], heights[l + 1], 3);
		output += widths[l + 1] * heights[l + 1] - widths[l] * heights[l];
	}
}

void init_summaries(struct summary *sum, int *val, int num)
{
	for (int b = 0, i0 = 0; i0 < num; ++b, i0 += BLOCK_SIZE) {
		int i1 = i0 + BLOCK_SIZE < num ? i0 + BLOCK_SIZE : num;
		int peak = 0;
		for (int i = i0; i < i1; ++i)
			if (peak < (val[i] & INT_MAX))
				peak = val[i] & INT_MAX;
		sum[b].peak = peak;
		sum[b].count = 0;
	}
}

int encode_plane(struct arith_writer *ac, struct model *m, int chan, int *val, int *pos, struct summary *sum, int num, int plane, int pass, int inner_width, int inner_height)
{
	int bit_mask = 1 << plane;
	int int_bits = sizeof(int) * 8;
	int sig_pos = int_bits - 2;
	int ref_pos = int_bits - 3;
	int vis_pos = int_bits - 4;
	int sgn_mask = INT_MIN;
	int sig_mask = 1 << sig_pos;
	int ref_mask = 1 << ref_pos;
	// already visited in this plane but still insignificant
	int vis_mask = 1 << vis_pos;
	int mag_mask = ~(sgn_mask | sig_mask | ref_mask | vis_mask);
	for (int b = 0, i0 = 0; i0 < num; ++b, i0 += BLOCK_SIZE) {
		int i1 = i0 + BLOCK_SIZE < num ? i0 + BLOCK_SIZE : num;
		if (!sum[b].count) {
			if (pass != PASS_REST)
				continue;
			int bit = sum[b].peak >= bit_mask;
			int ret = arith_put(ac, blk_context(m, chan, sum, b, i1 == num), bit);
			if (ret)
				return ret;
			if (!bit)
				continue;
		}
		if (pass == PASS_REFINE) {
			for (int i = i0; i < i1; ++i) {
				if (!(val[i] & ref_mask))
					continue;
				int ret = arith_put(ac, ref_context(m, val[i] & mag_mask, plane), !!(val[i] & bit_mask));
				if (ret)
					return ret;
			}
			continue;
		}
		for (int i = i0; sum[b].count < i1 - i0 && i < i1; ++i) {
			if (val[i] & (ref_mask | sig_mask | vis_mask) || !in_pass(m, chan, pos[i], pass))
				continue;
			int bit = !!(val[i] & bit_mask);
			int ret = arith_put(ac, sig_context(m, chan, pos[i]), bit);
			if (ret)
				return ret;
			if (!bit) {
				val[i] |= vis_mask;
				continue;
			}
			int neg = !!(val[i] & sgn_mask);
			ret = arith_put(ac, sgn_context(m, chan, pos[i], inner_width, inner_height), neg);
			if (ret)
				return ret;
			model_significant(m, chan, pos[i], neg);
			val[i] |= sig_mask;
			++sum[b].count;
		}
		if (pass != PASS_REST)
			continue;
		// get ready for the next plane
		int peak = 0;
		for (int i = i0; i < i1; ++i) {
			val[i] &= ~vis_mask;
			if (val[i] & sig_mask)
				val[i] ^= sig_mask | ref_mask;
			else if (!(val[i] & ref_mask) && peak < (val[i] & mag_mask))
				peak = val[i] & mag_mask;
		}
		sum[b].peak = peak;
	}
	return 0;
}

void encode_root(struct bits_writer *bits, int *val, int num)
{
	int max = 0;
	for (int i = 0; i < num; ++i)
		if (max < abs(val[i]))
			max = abs(val[i]);
	int cnt = 1 + ilog2(max);
	write_bits(bits, cnt, 5);
	for (int i = 0; cnt && i < num; ++i) {
		write_bits(bits, abs(val[i]), cnt);
		if (val[i])
			put_bit(bits, val[i] < 0);
	}
}

int to_sign_magnitude(int *val, int num)
{
	int max = 0;
	int int_bits = sizeof(int) * 8;
	int sig_pos = int_bits - 2;
	int ref_pos = int_bits - 3;
	int sgn_mask = INT_MIN;
	int sig_mask = 1 << sig_pos;
	int ref_mask = 1 << ref_pos;
	int mix_mask = sgn_mask | sig_mask | ref_mask;
	for (int i = 0; i < num; ++i) {
		int sgn = val[i] < 0;
		int mag = abs(val[i]);
		if (max < mag)
			max = mag;
		val[i] = (sgn ? sgn_mask : 0) | (mag & ~mix_mask);
	}
	return 1 + ilog2(max);
}

/*
Encode image into a newly allocated buffer stored at *output.
Truncate the output to capacity bytes if capacity is positive,
which fails if capacity is too small for the root image.
The buffer of image is destroyed in the process.
Return the number of bytes written or -1 on error.
*/
int photo_encode(unsigned char **output, struct image *image, int capacity)
{
	int width = image->width;
	int height = image->height;
	if (!valid_size(width, height))
		return -1;
	int min_len = 2;
	int total = width * height;
	int lengths[16], pixels[16], widths[16], heights[16];
	int levels = compute_lengths(lengths, pixels, widths, heights, width, height, min_len);
	int channels = image->channels;
	int color = channels == 3;
	image_to_fixed(image);
	if (color)
		ycocg_from_rgb(image);
	// large pictures need a lot of memory, so only what is needed at the same time is allocated
	float *work = malloc(sizeof(float) * 2 * channels * total);
	if (!work) {
		message("could not allocate memory\n");
		return -1;
	}
	forward_transform(image->buffer, image->buffer, work, min_len, width, height, width * channels, channels);
	free(work);
	int *buffer = malloc(sizeof(int) * channels * total);
	if (!buffer) {
		message("could not allocate memory\n");
		return -1;
	}
	linearization(buffer, image->buffer, widths, heights, lengths, levels, channels);
	free(image->buffer);
	image->buffer = 0;
	int planes[channels];
	for (int chan = 0; chan < channels; ++chan)
		planes[chan] = to_sign_magnitude(buffer + chan * total + pixels[0], total - pixels[0]);
	int offsets[16];
	int blocks = summary_offsets(offsets, pixels, levels);
	struct summary *sums = malloc(sizeof(struct summary) * channels * (blocks ? blocks : 1));
	if (!sums) {
		message("could not allocate memory\n");
		free(buffer);
		return -1;
	}
	for (int chan = 0; chan < channels; ++chan)
		for (int l = 0; l < levels; ++l)
			init_summaries(sums + chan * blocks + offsets[l], buffer + chan * total + pixels[l], pixels[l + 1] - pixels[l]);
	// capacity applies after the root image, which must be complete
	struct bytes_writer *bytes = bytes_writer(0);
	if (!bytes) {
		message("could not allocate memory\n");
		free(sums);
		free(buffer);
		return -1;
	}
	put_byte(bytes, 'B');
	put_byte(bytes, color ? '6' : '5');
	write_bytes(bytes, width - 1, 2);
	write_bytes(bytes, height - 1, 2);
	struct bits_writer *bits = bits_writer(bytes);
	int meta_data = bits_count(bits);
	message("%d bits for meta data\n", meta_data);
	for (int chan = 0; chan < channels; ++chan)
		encode_root(bits, buffer + chan * total, pixels[0]);
	int root_image = bits_count(bits);
	message("%d bits for root image\n", root_image - meta_data);
	for (int chan = 0; chan < channels; ++chan)
		write_bits(bits, planes[chan], 5);
	int minimum = (bits_count(bits) + 7) / 8;
	if (capacity > 0 && capacity < minimum) {
		message("capacity of %d bytes is too small, need at least %d bytes for the root image\n", capacity, minimum);
		close_bits_writer(bits);
		unsigned char *data;
		close_bytes_writer(bytes, &data);
		free(data);
		free(sums);
		free(buffer);
		return -1;
	}
	bytes_capacity(bytes, capacity);
	int planes_max = 0;
	for (int chan = 0; chan < channels; ++chan)
		if (planes_max < planes[chan])
			planes_max = planes[chan];
	int maximum = levels > planes_max ? levels : planes_max;
	int layers_max = 2 * maximum - 1;
	int cnt = bits_count(bits);
	close_bits_writer(bits);
	struct arith_writer writer, *ac = &writer;
	struct model model, *m = &model;
	arith_writer_begin(ac, bytes);
	if (model_begin(m, pixels, widths, heights, lengths, levels, channels)) {
		message("could not allocate memory\n");
		bytes->err = 1;
		goto end;
	}
	if (planes_max && planes_max == planes[0]) {
		int num = pixels[1] - pixels[0];
		for (int pass = 0; pass < PASSES; ++pass)
			if (encode_plane(ac, m, 0, buffer + pixels[0], m->pos + pixels[0], sums, num, planes[0] - 1, pass, widths[0], heights[0]))
				goto end;
	}
	for (int layers = 0; layers < layers_max; ++layers) {
		for (int pass = 0; pass < PASSES; ++pass) {
			for (int l = 0, *buf = buffer + pixels[0],
				num = pixels[l + 1] - pixels[l];
				l < levels && l <= layers + 1; buf += num, ++l,
				num = pixels[l + 1] - pixels[l]) {
				for (int chan = 0; chan < 1; ++chan) {
					int plane = planes_max - 1 - (layers + 1 - l);
					if (plane < 0 || plane >= planes[chan])
						continue;
					if (encode_plane(ac, m, chan, buf + chan * total, m->pos + pixels[l], sums + chan * blocks + offsets[l], num, plane, pass, widths[l], heights[l]))
						goto end;
				}
			}
			for (int l = 0, *buf = buffer + pixels[0],
				num = pixels[l + 1] - pixels[l];
				l < levels && l <= layers; buf += num, ++l,
				num = pixels[l + 1] - pixels[l]) {
				for (int chan = 1; chan < channels; ++chan) {
					int plane = planes_max - 1 - (layers - l);
					if (plane < 0 || plane >= planes[chan])
						continue;
					if (encode_plane(ac, m, chan, buf + chan * total, m->pos + pixels[l], sums + chan * blocks + offsets[l], num, plane, pass, widths[l], heights[l]))
						goto end;
				}
			}
		}
	}
	arith_flush(ac);
end:
	model_end(m);
	free(sums);
	free(buffer);
	cnt = 8 * bytes_count(bytes);
	int kib = (bytes_count(bytes) + 512) / 1024;
	int size = close_bytes_writer(bytes, output);
	if (size >= 0)
		message("%d bits (%d KiB) encoded\n", cnt, kib);
	return size;
}

