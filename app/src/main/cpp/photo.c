/*
Java native interface to the PHOTO codec

Copyright 2026 Ahmet Inan <inan@aicodix.de>
*/

#include <jni.h>
#include "photo/encoder.h"
#include "photo/decoder.h"

JNIEXPORT jintArray JNICALL
Java_com_aicodix_shredpix_MainActivity_decodePhoto(
	JNIEnv *env,
	jobject thiz,
	jbyteArray JNI_data,
	jintArray JNI_size) {

	(void)thiz;
	jbyte *data = (*env)->GetByteArrayElements(env, JNI_data, NULL);
	if (!data)
		return NULL;
	struct image *image = photo_decode((const unsigned char *)data, (*env)->GetArrayLength(env, JNI_data), -1);
	(*env)->ReleaseByteArrayElements(env, JNI_data, data, JNI_ABORT);
	if (!image)
		return NULL;
	int channels = image->channels;
	jintArray JNI_pixels = (*env)->NewIntArray(env, image->total);
	jint *pixels = JNI_pixels ? (*env)->GetIntArrayElements(env, JNI_pixels, NULL) : NULL;
	if (pixels) {
		for (int i = 0; i < image->total; ++i) {
			unsigned argb = 255;
			for (int c = 0; c < 3; ++c)
				argb = (argb << 8) | clamp_image(image->buffer[channels * i + (channels == 1 ? 0 : c)], 0, 255);
			pixels[i] = (jint)argb;
		}
		(*env)->ReleaseIntArrayElements(env, JNI_pixels, pixels, 0);
		jint size[2] = { image->width, image->height };
		(*env)->SetIntArrayRegion(env, JNI_size, 0, 2, size);
	}
	delete_image(image);
	return pixels ? JNI_pixels : NULL;
}

JNIEXPORT jbyteArray JNICALL
Java_com_aicodix_shredpix_MainActivity_encodePhoto(
	JNIEnv *env,
	jobject thiz,
	jintArray JNI_pixels,
	jint width,
	jint height,
	jint capacity) {

	(void)thiz;
	struct image *image = new_image(width, height, 3);
	if (!image)
		return NULL;
	jint *pixels = (*env)->GetIntArrayElements(env, JNI_pixels, NULL);
	if (!pixels) {
		delete_image(image);
		return NULL;
	}
	for (int i = 0; i < image->total; ++i)
		for (int c = 0; c < 3; ++c)
			image->buffer[3 * i + c] = (pixels[i] >> (8 * (2 - c))) & 255;
	(*env)->ReleaseIntArrayElements(env, JNI_pixels, pixels, JNI_ABORT);
	unsigned char *data;
	int size = photo_encode(&data, image, capacity);
	delete_image(image);
	if (size < 0)
		return NULL;
	jbyteArray JNI_data = (*env)->NewByteArray(env, size);
	if (JNI_data)
		(*env)->SetByteArrayRegion(env, JNI_data, 0, size, (const jbyte *)data);
	free(data);
	return JNI_data;
}
