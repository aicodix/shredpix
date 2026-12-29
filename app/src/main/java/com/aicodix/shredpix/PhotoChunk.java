/*
Get the original PHOTO bits out of a PNG picture

Copyright 2026 Ahmet Inan <inan@aicodix.de>
*/

package com.aicodix.shredpix;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.zip.CRC32;

// Assempix stores received PHOTO pictures as PNG, with the received bits in a chunk named phTO.
final class PhotoChunk {
	private static final int TYPE = 0x7068544F;
	private static final int IDAT = 0x49444154;
	private static final long SIGNATURE = 0x89504E470D0A1A0AL;

	private PhotoChunk() {
	}

	// Return the bits or null if there are none before the pixels or within the first bytesMax bytes.
	static byte[] extract(InputStream stream, int bytesMax) {
		try {
			DataInputStream input = new DataInputStream(stream);
			if (input.readLong() != SIGNATURE)
				return null;
			int remaining = bytesMax - 8;
			while (remaining >= 12) {
				int length = input.readInt();
				int type = input.readInt();
				remaining -= 12;
				if (type == IDAT || length < 0 || length > remaining)
					return null;
				remaining -= length;
				byte[] data = new byte[length];
				input.readFully(data);
				int check = input.readInt();
				if (type != TYPE)
					continue;
				CRC32 crc = new CRC32();
				crc.update(new byte[]{'p', 'h', 'T', 'O'});
				crc.update(data);
				return check == (int) crc.getValue() ? data : null;
			}
		} catch (IOException ignore) {
		}
		return null;
	}
}
