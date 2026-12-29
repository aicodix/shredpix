/*
Decoder for lossy photo compression based on the discrete wavelet transformation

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

// far more than any picture needs, but leaves room for the flags and FRACTION
#define PLANES_MAX 20

static inline void reconstruct_level(int *output, int **input, int index, int width, int n, int inner_width, int inner_height, int level_width, int level_height, int channels)
{
	// local copies, as stores to output could otherwise change them
	int *in[3];
	for (int chan = 0; chan < channels; ++chan)
		in[chan] = input[chan] + index;
	struct hilbert_walk walk;
	hilbert_begin(&walk, n, inner_width, inner_height, level_width, level_height);
	struct hilbert_frame *t = &walk.tile;
	while (hilbert_tile(&walk)) {
		int *out = output + channels * (width * t->oy + t->ox);
		int dx = channels * (t->a + width * t->c), dy = channels * (t->b + width * t->d);
		for (int i = 0; i < walk.count; ++i) {
			if (walk.clip && hilbert_clip(&walk, i))
				continue;
			int *p = out + dx * walk.tx[i] + dy * walk.ty[i];
			for (int chan = 0; chan < channels; ++chan)
				p[chan] = *in[chan]++;
		}
	}
}

void reconstruction(int *output, int **input, int *widths, int *heights, int *lengths, int levels, int channels)
{
	int index = 0;
	int width = widths[levels];
	for (int y = 0; y < heights[0]; ++y) {
		for (int x = 0; x < widths[0]; ++x) {
			for (int chan = 0; chan < channels; ++chan) {
				int v = input[chan][index];
				output[channels * (width * y + x) + chan] = v * (1 << FRACTION);
			}
			++index;
		}
	}
	for (int l = 0; l < levels; ++l) {
		// constant number of channels lets the compiler unroll the inner loop
		if (channels == 1)
			reconstruct_level(output, input, index, width, lengths[l + 1], widths[l], heights[l], widths[l + 1], heights[l + 1], 1);
		else
			reconstruct_level(output, input, index, width, lengths[l + 1], widths[l], heights[l], widths[l + 1], heights[l + 1], 3);
		index += widths[l + 1] * heights[l + 1] - widths[l] * heights[l];
	}
}

/*
Significant coefficients are kept twice as large, plus a one below their last known bit:
the lowest bit set tells how many bits are still missing, also if the data ends within a plane.
*/
int decode_plane(struct arith_reader *ac, struct model *m, int chan, int *val, int *pos, struct summary *sum, int num, int plane, int pass, int inner_width, int inner_height)
{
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
			int bit = arith_get(ac, blk_context(m, chan, sum, b, i1 == num));
			if (bit < 0)
				return bit;
			if (!bit)
				continue;
		}
		if (pass == PASS_REFINE) {
			for (int i = i0; i < i1; ++i) {
				if (!(val[i] & ref_mask))
					continue;
				int bit = arith_get(ac, ref_context(m, (val[i] & mag_mask) >> 1, plane));
				if (bit < 0)
					return bit;
				val[i] = (val[i] & ~(2 << plane)) | (2 * bit + 1) << plane;
			}
			continue;
		}
		for (int i = i0; sum[b].count < i1 - i0 && i < i1; ++i) {
			if (val[i] & (ref_mask | sig_mask | vis_mask) || !in_pass(m, chan, pos[i], pass))
				continue;
			int bit = arith_get(ac, sig_context(m, chan, pos[i]));
			if (bit < 0)
				return bit;
			if (!bit) {
				val[i] |= vis_mask;
				continue;
			}
			int neg = arith_get(ac, sgn_context(m, chan, pos[i], inner_width, inner_height));
			if (neg < 0)
				return neg;
			model_significant(m, chan, pos[i], neg);
			val[i] |= (neg ? sgn_mask : 0) | sig_mask | 3 << plane;
			++sum[b].count;
		}
		if (pass != PASS_REST)
			continue;
		// get ready for the next plane
		for (int i = i0; i < i1; ++i) {
			val[i] &= ~vis_mask;
			if (val[i] & sig_mask)
				val[i] ^= sig_mask | ref_mask;
		}
	}
	return 0;
}

/*
From twice the sign and magnitude to the best estimate, with FRACTION bits after the binary point.
Rounded to v, with the lowest p bits missing, the original magnitude was between v - 1/2 and v + 2^p - 1/2.
Smaller ones are more likely, so the estimate is a bit below the middle, the more so the less is known.
*/
void from_sign_magnitude(int *buf, int num)
{
	int int_bits = sizeof(int) * 8;
	int sig_pos = int_bits - 2;
	int ref_pos = int_bits - 3;
	int vis_pos = int_bits - 4;
	int sgn_mask = INT_MIN;
	int sig_mask = 1 << sig_pos;
	int ref_mask = 1 << ref_pos;
	int vis_mask = 1 << vis_pos;
	for (int i = 0; i < num; ++i) {
		int mag = buf[i] & ~(sgn_mask | sig_mask | ref_mask | vis_mask);
		int val = 0;
		if (mag) {
			int plane = __builtin_ctz(mag), known = mag >> (plane + 1);
			// in 128ths of the missing range
			int part = known == 1 ? 51 : known < 4 ? 58 : 61;
			val = (known << (plane + FRACTION)) - (1 << (FRACTION - 1)) + ((part << plane) >> (7 - FRACTION));
		}
		buf[i] = buf[i] & sgn_mask ? -val : val;
	}
}

int decode_root(struct bits_reader *bits, int *val, int num)
{
	int cnt, ret = read_bits(bits, &cnt, 5);
	if (ret)
		return ret;
	if (cnt > PLANES_MAX)
		return -1;
	for (int i = 0; cnt && i < num; ++i) {
		ret = read_bits(bits, val + i, cnt);
		if (ret)
			return ret;
		if (val[i] && (ret = get_bit(bits)))
			val[i] = -val[i];
		if (ret < 0)
			return ret;
	}
	return 0;
}

/*
Decode size bytes of data into a newly allocated image.
Decode only up to pixels_max pixels for a preview if pixels_max is not negative.
Return the image or 0 on error.
*/
struct image *photo_decode(const unsigned char *data, int size, int pixels_max)
{
	struct bytes_reader *bytes = bytes_reader(data, size);
	if (!bytes) {
		message("could not allocate memory\n");
		return 0;
	}
	int letter = get_byte(bytes);
	int number = get_byte(bytes);
	if (letter != 'B' || (number != '5' && number != '6')) {
		message("not a photo file\n");
		close_bytes_reader(bytes);
		return 0;
	}
	int color = number == '6';
	int width, height;
	if (read_bytes(bytes, &width, 2) || read_bytes(bytes, &height, 2)) {
		message("data ends within the header\n");
		close_bytes_reader(bytes);
		return 0;
	}
	++width;
	++height;
	if (!valid_size(width, height)) {
		close_bytes_reader(bytes);
		return 0;
	}
	int min_len = 2;
	int full_width = width, full_height = height;
	struct bits_reader *bits = bits_reader(bytes);
	int lengths[16], pixels[16], widths[16], heights[16];
	int levels = compute_lengths(lengths, pixels, widths, heights, width, height, min_len);
	int levels_max = levels;
	if (pixels_max >= 0) {
		while (levels_max > 0 && pixels[levels_max] > pixels_max)
			--levels_max;
		width = widths[levels_max];
		height = heights[levels_max];
	}
	int total = width * height;
	int channels = color ? 3 : 1;
	int *buffers[3] = { 0, 0, 0 };
	int planes[3];
	int offsets[16];
	int blocks = summary_offsets(offsets, pixels, levels);
	struct summary *sums = calloc(channels * (blocks ? blocks : 1), sizeof(struct summary));
	if (!sums) {
		message("could not allocate memory\n");
		goto fail;
	}
	for (int chan = 0; chan < channels; ++chan) {
		if (!(buffers[chan] = calloc(total, sizeof(int)))) {
			message("could not allocate memory\n");
			goto fail;
		}
	}
	for (int chan = 0; chan < channels; ++chan)
		if (decode_root(bits, buffers[chan], pixels[0]))
			goto root;
	for (int chan = 0; chan < channels; ++chan)
		if (read_bits(bits, planes + chan, 5) || planes[chan] > PLANES_MAX)
			goto root;
	int planes_max = 0;
	for (int chan = 0; chan < channels; ++chan)
		if (planes_max < planes[chan])
			planes_max = planes[chan];
	int maximum = levels > planes_max ? levels : planes_max;
	int layers_max = 2 * maximum - 1;
	int level = -1;
	struct arith_reader reader, *ac = &reader;
	struct model model, *m = &model;
	arith_reader_begin(ac, bytes);
	if (model_begin(m, pixels, widths, heights, lengths, levels_max, channels)) {
		message("could not allocate memory\n");
		model_end(m);
		goto fail;
	}
	if (!levels_max)
		goto end;
	if (!planes_max) {
		level = levels_max - 1;
		goto end;
	}
	if (planes_max == planes[0]) {
		int num = pixels[1] - pixels[0];
		level = 0;
		for (int pass = 0; pass < PASSES; ++pass)
			if (decode_plane(ac, m, 0, buffers[0] + pixels[0], m->pos + pixels[0], sums, num, planes[0] - 1, pass, widths[0], heights[0]))
				goto end;
	}
	for (int layers = 0; layers < layers_max; ++layers) {
		for (int pass = 0; pass < PASSES; ++pass) {
			for (int l = 0, off = pixels[0],
				num = pixels[l + 1] - pixels[l];
				l < levels && l <= layers + 1; off += num, ++l,
				num = pixels[l + 1] - pixels[l]) {
				// nothing of a new level is coded before the last pass
				if (l >= levels_max && pass != PASS_REST)
					break;
				if (l >= levels_max)
					goto end;
				for (int chan = 0; chan < 1; ++chan) {
					int plane = planes_max - 1 - (layers + 1 - l);
					if (plane < 0 || plane >= planes[chan])
						continue;
					if (level < l && pass == PASS_REST)
						level = l;
					if (decode_plane(ac, m, chan, buffers[chan] + off, m->pos + pixels[l], sums + chan * blocks + offsets[l], num, plane, pass, widths[l], heights[l]))
						goto end;
				}
			}
			for (int l = 0, off = pixels[0],
				num = pixels[l + 1] - pixels[l];
				l < levels && l <= layers; off += num, ++l,
				num = pixels[l + 1] - pixels[l]) {
				// nothing of a new level is coded before the last pass
				if (l >= levels_max && pass != PASS_REST)
					break;
				if (l >= levels_max)
					goto end;
				for (int chan = 1; chan < channels; ++chan) {
					int plane = planes_max - 1 - (layers - l);
					if (plane < 0 || plane >= planes[chan])
						continue;
					if (level < l && pass == PASS_REST)
						level = l;
					if (decode_plane(ac, m, chan, buffers[chan] + off, m->pos + pixels[l], sums + chan * blocks + offsets[l], num, plane, pass, widths[l], heights[l]))
						goto end;
				}
			}
		}
	}
end:
	free(sums);
	model_end(m);
	close_bits_reader(bits);
	close_bytes_reader(bytes);
	for (int chan = 0; chan < channels; ++chan)
		from_sign_magnitude(buffers[chan] + pixels[0], pixels[level + 1] - pixels[0]);
	levels = level + 1;
	width = widths[levels];
	height = heights[levels];
	total = pixels[levels];
	// large pictures need a lot of memory, so only what is needed at the same time is allocated
	struct image *image = new_image(width, height, channels);
	if (image)
		reconstruction(image->buffer, buffers, widths, heights, lengths, levels, channels);
	for (int chan = 0; chan < channels; ++chan)
		free(buffers[chan]);
	float *work = image ? malloc(sizeof(float) * inverse97_work(width, height, channels, full_width, full_height)) : 0;
	if (!work) {
		message("could not allocate memory\n");
		if (image)
			delete_image(image);
		return 0;
	}
	inverse_transform(image->buffer, image->buffer, work, min_len, width, height, width * channels, channels, full_width, full_height);
	free(work);
	if (color)
		rgb_from_ycocg(image);
	image_from_fixed(image);
	return image;
root:
	if (bytes->pos >= bytes->size)
		message("data ends within the root image, which must be complete\n");
	else
		message("invalid root image\n");
fail:
	free(sums);
	for (int chan = 0; chan < channels; ++chan)
		free(buffers[chan]);
	close_bits_reader(bits);
	close_bytes_reader(bytes);
	return 0;
}

