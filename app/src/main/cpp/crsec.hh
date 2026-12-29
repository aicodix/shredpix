/*
Cauchy Reed Solomon Erasure Coding

Copyright 2026 Ahmet Inan <inan@aicodix.de>
*/

#pragma once

#include <cstdint>
#include <cstring>
#include <algorithm>

#include "crc.hh"
#include "galois_field.hh"
#include "cauchy_reed_solomon_erasure_coding.hh"

class CauchyReedSolomonErasureCoding {
	typedef CODE::GaloisField<16, 0b10001000000001011, uint16_t> GaloisField;
#ifdef __AVX2__
	static const int SIMD = 32;
#else
	static const int SIMD = 16;
#endif
	static const int block_bytes = 5376;
	GaloisField instance;
	CODE::CRC<uint32_t> crc32;
	CODE::CauchyReedSolomonErasureCoding<GaloisField> crs;
	alignas(SIMD) uint8_t mesg[12 * block_bytes], block[block_bytes];
public:
	static const int overhead = 14;
	static const int payload_bytes = 5380;
	static const int count_max = 12;

	CauchyReedSolomonErasureCoding() : crc32(0x8F6E37A0) {}

	// any count chunks with different ident, each at least count, are enough to recover data
	bool chunk(uint8_t *payload, const uint8_t *data, int size, int count, int ident) {
		if (count < 1 || count > count_max || ident < count || ident > 65535)
			return false;
		if (size < count || size > count * (payload_bytes - overhead))
			return false;
		int copy = (size + count - 1) / count;
		std::memset(mesg, 0, sizeof(mesg));
		for (int i = 0; i < count; ++i)
			std::memcpy(mesg + i * block_bytes, data + i * copy, std::min(copy, std::max(size - i * copy, 0)));
		crs.encode(mesg, block, ident, block_bytes, count);
		crc32.reset();
		for (int i = 0; i < size; ++i)
			crc32(data[i]);
		uint32_t check = crc32();
		std::memcpy(payload, "CRS", 3);
		for (int i = 0; i < 2; ++i)
			payload[3 + i] = (count - 1) >> (8 * i);
		for (int i = 0; i < 2; ++i)
			payload[5 + i] = ident >> (8 * i);
		for (int i = 0; i < 3; ++i)
			payload[7 + i] = (size - 1) >> (8 * i);
		for (int i = 0; i < 4; ++i)
			payload[10 + i] = check >> (8 * i);
		std::memcpy(payload + overhead, block, payload_bytes - overhead);
		return true;
	}
};
