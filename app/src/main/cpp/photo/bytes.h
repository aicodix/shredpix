/*
Read and write bytes to and from memory

Copyright 2024 Ahmet Inan <xdsopl@gmail.com>
*/

#pragma once

#include "libc.h"

struct bytes_reader {
	const unsigned char *data;
	int size;
	int pos;
};

struct bytes_writer {
	unsigned char *data;
	int size;
	int cnt;
	int cap;
	int err;
};

struct bytes_reader *bytes_reader(const unsigned char *data, int size)
{
	struct bytes_reader *bytes = malloc(sizeof(struct bytes_reader));
	if (!bytes)
		return 0;
	bytes->data = data;
	bytes->size = size;
	bytes->pos = 0;
	return bytes;
}

struct bytes_writer *bytes_writer(int capacity)
{
	struct bytes_writer *bytes = malloc(sizeof(struct bytes_writer));
	if (!bytes)
		return 0;
	bytes->data = 0;
	bytes->size = 0;
	bytes->cnt = 0;
	bytes->cap = capacity;
	bytes->err = 0;
	return bytes;
}

void bytes_capacity(struct bytes_writer *bytes, int capacity)
{
	bytes->cap = capacity;
}

int bytes_count(struct bytes_writer *bytes)
{
	return bytes->cnt;
}

void close_bytes_reader(struct bytes_reader *bytes)
{
	free(bytes);
}

int close_bytes_writer(struct bytes_writer *bytes, unsigned char **data)
{
	int cnt = bytes->err ? -1 : bytes->cnt;
	*data = 0;
	if (cnt < 0)
		free(bytes->data);
	else
		*data = bytes->data;
	free(bytes);
	return cnt;
}

int put_byte(struct bytes_writer *bytes, int b)
{
	if (bytes->err)
		return -1;
	if (bytes->cap > 0 && bytes->cnt >= bytes->cap)
		return -2;
	if (bytes->cnt >= bytes->size) {
		int size = bytes->size ? 2 * bytes->size : 4096;
		if (bytes->cap > 0 && size > bytes->cap)
			size = bytes->cap;
		unsigned char *data = realloc(bytes->data, size);
		if (!data) {
			message("could not allocate memory\n");
			bytes->err = 1;
			return -1;
		}
		bytes->data = data;
		bytes->size = size;
	}
	bytes->data[bytes->cnt++] = b;
	return 0;
}

int write_bytes(struct bytes_writer *bytes, int b, int n)
{
	for (int i = 0; i < 8 * n; i += 8) {
		int ret = put_byte(bytes, b >> i);
		if (ret)
			return ret;
	}
	return 0;
}

int get_byte(struct bytes_reader *bytes)
{
	if (bytes->pos >= bytes->size) {
		message("reached end of data\n");
		return -1;
	}
	return bytes->data[bytes->pos++];
}

int read_bytes(struct bytes_reader *bytes, int *b, int n)
{
	int a = 0;
	for (int i = 0; i < 8 * n; i += 8) {
		int b = get_byte(bytes);
		if (b < 0)
			return b;
		a |= b << i;
	}
	*b = a;
	return 0;
}
