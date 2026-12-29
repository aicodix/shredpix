/*
Encoder for COFDMTV

Copyright 2021 Ahmet Inan <inan@aicodix.de>
*/

package com.aicodix.shredpix;

import androidx.activity.EdgeToEdge;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.appcompat.app.AppCompatDelegate;
import androidx.core.content.IntentCompat;
import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Matrix;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.provider.MediaStore;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.LinearLayout;

import com.aicodix.shredpix.databinding.ActivityMainBinding;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Locale;
import java.util.Random;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends AppCompatActivity {

	// Used to load the 'shredpix' library on application startup.
	static {
		System.loadLibrary("shredpix");
	}

	private final int payloadSize = 5380;
	private final int chunkSize = payloadSize - 14;
	private boolean lossyCompression;
	private boolean fancyHeader;
	private boolean ultrasonicEnabled;
	private int noiseSymbols;
	private int sampleRate;
	private int channelSelect;
	private int operationMode;
	private int carrierFrequency;
	private int minCarrierFrequency;
	private int maxCarrierFrequency;
	private String callSign;
	private String imageFormat;
	private String pixelCount;
	private int chunkCount;
	private AudioTrack audioTrack;
	private short[] audioBuffer;
	private byte[] payload;
	private byte[] receivedPhoto;
	private byte[] sendingPayload;
	private int sendingChunks;
	private int chunksLeft;
	private final HashSet<Integer> sentChunks = new HashSet<>();
	private final Random random = new Random();
	private boolean doRecode;
	private boolean encoderOkay;
	private boolean payloadOkay;
	private int orientation;
	private Bitmap sourceBitmap;
	private Bitmap resizedBitmap;
	private ActivityMainBinding binding;
	private Handler handler;
	private final ExecutorService executor = Executors.newSingleThreadExecutor();
	private Menu menu;

	private native boolean createEncoder(int sampleRate);

	private native void configureEncoder(byte[] payload, byte[] callSign, int operationMode, int carrierFrequency, int noiseSymbols, boolean fancyHeader, boolean moreFollows);

	private native boolean produceEncoder(short[] audioBuffer, int channelSelect);

	private native void destroyEncoder();

	private native byte[] encodePhoto(int[] pixels, int width, int height, int capacity);

	private native int[] decodePhoto(byte[] data, int[] size);

	private native byte[] encodeChunk(byte[] data, int blockCount, int blockIdent);

	private final AudioTrack.OnPlaybackPositionUpdateListener audioListener = new AudioTrack.OnPlaybackPositionUpdateListener() {
		@Override
		public void onMarkerReached(AudioTrack ignore) {

		}

		@Override
		public void onPeriodicNotification(AudioTrack audioTrack) {
			if (produceEncoder(audioBuffer, channelSelect) || (configureChunk() && produceEncoder(audioBuffer, channelSelect))) {
				audioTrack.write(audioBuffer, 0, audioBuffer.length);
			} else {
				audioTrack.stop();
				doneSending();
			}
		}
	};

	private void initAudioTrack() {
		if (audioTrack != null) {
			boolean rateChanged = audioTrack.getSampleRate() != sampleRate;
			boolean channelChanged = audioTrack.getChannelCount() != (channelSelect == 0 ? 1 : 2);
			if (!rateChanged && !channelChanged)
				return;
			audioTrack.stop();
			audioTrack.release();
		}
		int channelConfig = AudioFormat.CHANNEL_OUT_MONO;
		int channelCount = 1;
		if (channelSelect != 0) {
			channelCount = 2;
			channelConfig = AudioFormat.CHANNEL_OUT_STEREO;
		}
		int audioFormat = AudioFormat.ENCODING_PCM_16BIT;
		int sampleSize = 2;
		int symbolLength = (1280 * sampleRate) / 8000;
		int guardLength = symbolLength / 8;
		int extendedLength = symbolLength + guardLength;
		int bufferSize = 5 * extendedLength * sampleSize * channelCount;
		AudioAttributes audioAttributes = new AudioAttributes.Builder()
			.setUsage(AudioAttributes.USAGE_MEDIA)
			.setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
			.build();
		AudioFormat outputFormat = new AudioFormat.Builder()
			.setEncoding(audioFormat)
			.setSampleRate(sampleRate)
			.setChannelMask(channelConfig)
			.build();
		audioTrack = new AudioTrack.Builder()
			.setAudioAttributes(audioAttributes)
			.setAudioFormat(outputFormat)
			.setBufferSizeInBytes(bufferSize)
			.setTransferMode(AudioTrack.MODE_STREAM)
			.build();
		audioBuffer = new short[extendedLength * channelCount];
		audioTrack.setPlaybackPositionUpdateListener(audioListener);
		audioTrack.setPositionNotificationPeriod(extendedLength);
	}

	private void initEncoder() {
		encoderOkay = createEncoder(sampleRate);
		int icon = R.drawable.outline_send_24;
		if (!payloadOkay)
			icon = R.drawable.outline_disc_full_24;
		if (!encoderOkay)
			icon = R.drawable.outline_error_outline_24;
		menu.findItem(R.id.action_encode).setIcon(icon);
		menu.findItem(R.id.action_encode).setEnabled(payloadOkay && encoderOkay);
	}

	private InputStream openStream(Intent intent) {
		String action = intent.getAction();
		if (action == null)
			return null;
		if (!action.equals(Intent.ACTION_SEND))
			return null;
		String type = intent.getType();
		if (type == null)
			return null;
		if (!type.startsWith("image/"))
			return null;
		Uri uri = intent.getData();
		if (intent.hasExtra(Intent.EXTRA_STREAM))
			uri = IntentCompat.getParcelableExtra(intent, Intent.EXTRA_STREAM, Uri.class);
		if (uri == null)
			return null;
		ContentResolver resolver = getContentResolver();
		InputStream stream;
		try {
			stream = resolver.openInputStream(uri);
		} catch (Exception ignore) {
			return null;
		}
		orientation = 0;
		try {
			Cursor cursor = resolver.query(uri, new String[]{MediaStore.Images.ImageColumns.ORIENTATION}, null, null, null);
			if (cursor != null) {
				if (cursor.moveToFirst())
					orientation = cursor.getInt(0);
				cursor.close();
			}
		} catch (Exception ignore) {
		}
		return stream;
	}

	private Bitmap photoBitmap(byte[] data) {
		int[] size = new int[2];
		int[] pixels = decodePhoto(data, size);
		if (pixels == null)
			return null;
		return Bitmap.createBitmap(pixels, size[0], size[1], Bitmap.Config.ARGB_8888);
	}

	// Bitmap.sameAs() must not run on the main thread, so compare the pixels
	private boolean samePhoto(byte[] a, byte[] b) {
		int[] sizeA = new int[2];
		int[] sizeB = new int[2];
		int[] pixelsA = decodePhoto(a, sizeA);
		int[] pixelsB = decodePhoto(b, sizeB);
		return pixelsA != null && Arrays.equals(sizeA, sizeB) && Arrays.equals(pixelsA, pixelsB);
	}

	private int photoCapacity() {
		return chunkCount > 1 ? chunkCount * chunkSize : payloadSize;
	}

	// PHOTO data can be cut anywhere, so more than what fits is the same as encoded for our size.
	private byte[] cutPhoto(byte[] photo) {
		int size = Math.min(photo.length, photoCapacity());
		return Arrays.copyOf(photo, Math.max(size, payloadSize));
	}

	// Send the original bits again instead of encoding the decoded picture once more.
	private Bitmap reusePhoto(byte[] photo) {
		if (photo.length < 6)
			return null;
		int width = ((photo[3] & 255) << 8) + (photo[2] & 255) + 1;
		int height = ((photo[5] & 255) << 8) + (photo[4] & 255) + 1;
		if (Math.min(width, height) < 16 || Math.max(width, height) > 1024)
			return null;
		byte[] data = cutPhoto(photo);
		Bitmap bitmap = photoBitmap(data);
		if (bitmap == null)
			return null;
		// the zeros after the data only do no harm if the data was complete
		if (photo.length < payloadSize && !samePhoto(photo, data))
			return null;
		payload = data;
		receivedPhoto = photo;
		enableRecoding(false);
		return bitmap;
	}

	private Bitmap decodeStream(InputStream stream) {
		int bufferBytes = 1 << 20;
		if (!stream.markSupported())
			stream = new BufferedInputStream(stream, bufferBytes);
		stream.mark(bufferBytes);
		byte[] photo = PhotoChunk.extract(stream, bufferBytes);
		try {
			stream.reset();
		} catch (IOException ignore) {
			return null;
		}
		if (photo != null) {
			Bitmap bitmap = reusePhoto(photo);
			if (bitmap != null)
				return bitmap;
		}
		BitmapFactory.Options options = new BitmapFactory.Options();
		options.inJustDecodeBounds = true;
		boolean useStream = true;
		try {
			int size = stream.available();
			if (size > 0 && size <= payloadSize) {
				payload = new byte[payloadSize];
				if (size == stream.read(payload, 0, size)) {
					for (int i = size; i < payloadSize; ++i)
						payload[i] = 0;
					BitmapFactory.decodeByteArray(payload, 0, payload.length, options);
					useStream = false;
				} else {
					return null;
				}
			}
		} catch (IOException ignore) {
		}
		if (useStream) {
			stream.mark(bufferBytes);
			BitmapFactory.decodeStream(stream, null, options);
		}
		String type = options.outMimeType;
		if (type == null)
			return null;
		if (!(type.equals("image/jpeg") || type.equals("image/png") || type.equals("image/webp") || type.equals("image/avif")))
			return null;
		int minLength = 16;
		if (Math.min(options.outWidth, options.outHeight) < minLength)
			return null;
		try {
			if (useStream)
				stream.reset();
		} catch (Exception ignore) {
			return null;
		}
		int maxLength = 1024;
		boolean recode = Math.max(options.outWidth, options.outHeight) > maxLength;
		if (recode) {
			options.inSampleSize = 1;
			while (Math.max(options.outWidth, options.outHeight) / options.inSampleSize > maxLength)
				options.inSampleSize *= 2;
		}
		options.inJustDecodeBounds = false;
		Bitmap bitmap;
		if (useStream)
			bitmap = BitmapFactory.decodeStream(stream, null, options);
		else
			bitmap = BitmapFactory.decodeByteArray(payload, 0, payload.length, options);
		if (bitmap == null)
			return null;
		if (!recode && useStream) {
			try {
				int size = stream.available();
				if (size > 0 && size <= payloadSize) {
					stream.reset();
					payload = new byte[payloadSize];
					if (size == stream.read(payload, 0, size)) {
						for (int i = size; i < payloadSize; ++i)
							payload[i] = 0;
					} else {
						recode = true;
					}
				} else {
					recode = true;
				}
			} catch (IOException ignore) {
				recode = true;
			}
		}
		receivedPhoto = null;
		enableRecoding(recode);
		if (recode && orientation > 0) {
			int width = bitmap.getWidth();
			int height = bitmap.getHeight();
			Matrix matrix = new Matrix();
			matrix.postRotate(orientation);
			bitmap = Bitmap.createBitmap(bitmap, 0, 0, width, height, matrix, true);
		}
		return bitmap;
	}

	private static Bitmap resizeBitmap(Bitmap bitmap, String pixels) {
		int pixelsMax;
		switch (pixels) {
			case "1M":
				pixelsMax = 1 << 20;
				break;
			case "512K":
				pixelsMax = 1 << 19;
				break;
			case "256K":
				pixelsMax = 1 << 18;
				break;
			case "128K":
				pixelsMax = 1 << 17;
				break;
			case "64K":
				pixelsMax = 1 << 16;
				break;
			case "32K":
				pixelsMax = 1 << 15;
				break;
			case "16K":
				pixelsMax = 1 << 14;
				break;
			default:
				return null;
		}
		int width = bitmap.getWidth();
		int height = bitmap.getHeight();
		while (width * height > pixelsMax) {
			width /= 2;
			height /= 2;
		}
		return Bitmap.createScaledBitmap(bitmap, width, height, true);
	}

	// before Android 11, there is only WEBP, which compresses lossless at quality 100 since Android 10
	@SuppressWarnings("deprecation")
	private static Bitmap.CompressFormat legacyWebP() {
		return Bitmap.CompressFormat.WEBP;
	}

	private byte[] compressPhoto(Bitmap bitmap, int capacity) {
		int width = bitmap.getWidth();
		int height = bitmap.getHeight();
		int[] pixels = new int[width * height];
		bitmap.getPixels(pixels, 0, width, 0, 0, width, height);
		byte[] data = encodePhoto(pixels, width, height, capacity);
		return data != null ? Arrays.copyOf(data, Math.max(data.length, payloadSize)) : null;
	}

	private byte[] encodeBitmap(Bitmap bitmap, String type, boolean lossy) {
		Bitmap.CompressFormat format;
		boolean bisect = true;
		int lowerQuality = 0;
		int higherQuality = 100;
		int quality = lowerQuality;
		switch (type) {
			case "JPEG":
				format = Bitmap.CompressFormat.JPEG;
				break;
			case "PNG":
				format = Bitmap.CompressFormat.PNG;
				bisect = false;
				break;
			case "WebP":
				if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
					format = lossy ? Bitmap.CompressFormat.WEBP_LOSSY : Bitmap.CompressFormat.WEBP_LOSSLESS;
				} else {
					format = legacyWebP();
					if (Build.VERSION.SDK_INT == Build.VERSION_CODES.Q) {
						if (lossy)
							higherQuality = 99;
						else
							quality = 100;
					} else if (!lossy) {
						return null;
					}
				}
				if (!lossy)
					bisect = false;
				break;
			default:
				return null;
		}
		ByteArrayOutputStream stream = new ByteArrayOutputStream(payloadSize);
		if (!bitmap.compress(format, quality, stream))
			return null;
		if (bisect && stream.size() <= payloadSize) {
			int testQuality = higherQuality;
			ByteArrayOutputStream testStream = new ByteArrayOutputStream(payloadSize);
			if (!bitmap.compress(format, testQuality, testStream))
				return null;
			if (testStream.size() <= payloadSize) {
				stream = testStream;
//				quality = testQuality;
			} else {
				for (testQuality = (lowerQuality + higherQuality + 1) / 2; testQuality != quality && testQuality != lowerQuality && testQuality != higherQuality; testQuality = (lowerQuality + higherQuality + 1) / 2) {
					testStream = new ByteArrayOutputStream(payloadSize);
					if (!bitmap.compress(format, testQuality, testStream))
						return null;
					if (testStream.size() > payloadSize) {
						higherQuality = testQuality;
						if (testStream.size() < stream.size()) {
							stream = testStream;
							quality = testQuality;
						}
					} else {
						lowerQuality = testQuality;
						if (testStream.size() > stream.size() || stream.size() > payloadSize) {
							stream = testStream;
							quality = testQuality;
						}
					}
				}
			}
		}
		while (stream.size() < payloadSize)
			stream.write(0);
		return stream.toByteArray();
	}

	@Override
	protected void onNewIntent(Intent intent) {
		super.onNewIntent(intent);
		InputStream stream = openStream(intent);
		if (stream == null)
			return;
		Bitmap bitmap = decodeStream(stream);
		if (bitmap == null)
			return;
		sourceBitmap = bitmap;
		sourceBitmap.setHasAlpha(false);
		binding.image.setImageBitmap(sourceBitmap);
		if (doRecode) {
			busyRecoding();
			handler.postDelayed(finishCreate, 1000);
		}
	}

	@Override
	public void onConfigurationChanged(@NonNull Configuration config) {
		super.onConfigurationChanged(config);
		changeLayoutOrientation(config);
	}

	private void changeLayoutOrientation(@NonNull Configuration config) {
		if (config.orientation == Configuration.ORIENTATION_LANDSCAPE)
			binding.content.setOrientation(LinearLayout.HORIZONTAL);
		else
			binding.content.setOrientation(LinearLayout.VERTICAL);
		handleInsets();
	}

	private void handleInsets() {
		ViewCompat.setOnApplyWindowInsetsListener(findViewById(R.id.main), (v, insets) -> {
			Insets systemBars = insets.getInsets(WindowInsetsCompat.Type.systemBars());
			v.setPadding(systemBars.left, systemBars.top, systemBars.right, systemBars.bottom);
			return insets;
		});
	}

	private String[] carrierValues() {
		int count = (maxCarrierFrequency - minCarrierFrequency) / 50 + 1;
		String[] values = new String[count];
		for (int i = 0; i < count; ++i)
			values[i] = String.format(Locale.US, "%d", i * 50 + minCarrierFrequency);
		return values;
	}

	private byte[] callTerm() {
		return Arrays.copyOf(callSign.getBytes(StandardCharsets.US_ASCII), callSign.length() + 1);
	}

	private void setInputType(ViewGroup np, int it) {
		int count = np.getChildCount();
		for (int i = 0; i < count; i++) {
			final View child = np.getChildAt(i);
			if (child instanceof ViewGroup) {
				setInputType((ViewGroup) child, it);
			} else if (child instanceof EditText) {
				EditText et = (EditText) child;
				et.setInputType(it);
				break;
			}
		}
	}

	private final TextWatcher callListener = new TextWatcher() {
		@Override
		public void beforeTextChanged(CharSequence charSequence, int i, int i1, int i2) {

		}

		@Override
		public void onTextChanged(CharSequence charSequence, int i, int i1, int i2) {

		}

		@Override
		public void afterTextChanged(Editable editable) {
			callSign = editable.toString();
		}
	};

	// Bitmap.compress() must not run on the main thread, so resize and compress on a worker thread
	// and show the result on the main thread
	private void recode(boolean resize) {
		Bitmap source = resize ? sourceBitmap : resizedBitmap;
		String type = imageFormat;
		String pixels = type.equals("PHOTO") ? "1M" : pixelCount;
		boolean lossy = lossyCompression;
		int capacity = type.equals("PHOTO") ? photoCapacity() : payloadSize;
		executor.execute(() -> {
			Bitmap resized = resize && source != null ? resizeBitmap(source, pixels) : source;
			if (resize && resized != null)
				resized.setHasAlpha(false);
			byte[] data = null;
			if (resized != null)
				data = type.equals("PHOTO") ? compressPhoto(resized, capacity) : encodeBitmap(resized, type, lossy);
			Bitmap preview = null;
			if (data != null)
				preview = type.equals("PHOTO") ? photoBitmap(data) : BitmapFactory.decodeByteArray(data, 0, data.length);
			if (preview != null)
				preview.setHasAlpha(false);
			Bitmap decoded = preview;
			byte[] encoded = data;
			handler.post(() -> {
				if (resize) {
					resizedBitmap = resized;
					if (resized != null)
						binding.image.setImageBitmap(resized);
				}
				payloadOkay = false;
				if (resized != null) {
					payload = encoded;
					if (decoded != null) {
						binding.image.setImageBitmap(decoded);
						payloadOkay = encoded.length <= capacity;
					}
				}
				doneRecoding();
			});
		});
	}

	private final AdapterView.OnItemSelectedListener formatListener = new AdapterView.OnItemSelectedListener() {
		@Override
		public void onItemSelected(AdapterView<?> adapterView, View view, int i, long l) {
			String oldFormat = imageFormat;
			imageFormat = adapterView.getItemAtPosition(i).toString();
			updateCompressionMethodButton(true);
			updatePixelsVisibility();
			if (doRecode) {
				busyRecoding();
				// PHOTO ignores the selected size
				recode(oldFormat.equals("PHOTO") != imageFormat.equals("PHOTO"));
			}
		}

		@Override
		public void onNothingSelected(AdapterView<?> adapterView) {

		}
	};

	private final CompoundButton.OnCheckedChangeListener lossyListener = new CompoundButton.OnCheckedChangeListener() {
		@Override
		public void onCheckedChanged(@NonNull CompoundButton buttonView, boolean isChecked) {
			lossyCompression = isChecked;
			if (doRecode) {
				busyRecoding();
				recode(false);
			}
		}
	};


	private final AdapterView.OnItemSelectedListener pixelsListener = new AdapterView.OnItemSelectedListener() {
		@Override
		public void onItemSelected(AdapterView<?> adapterView, View view, int i, long l) {
			pixelCount = adapterView.getItemAtPosition(i).toString();
			if (doRecode) {
				busyRecoding();
				recode(true);
			}
		}

		@Override
		public void onNothingSelected(AdapterView<?> adapterView) {

		}
	};

	private final AdapterView.OnItemSelectedListener chunksListener = new AdapterView.OnItemSelectedListener() {
		@Override
		public void onItemSelected(AdapterView<?> adapterView, View view, int i, long l) {
			if (chunkCount == i + 1)
				return;
			chunkCount = i + 1;
			if (receivedPhoto != null) {
				Bitmap bitmap = reusePhoto(receivedPhoto);
				if (bitmap != null) {
					bitmap.setHasAlpha(false);
					sourceBitmap = bitmap;
					binding.image.setImageBitmap(bitmap);
				}
			} else if (doRecode) {
				busyRecoding();
				recode(false);
			}
		}

		@Override
		public void onNothingSelected(AdapterView<?> adapterView) {

		}
	};

	private void updateCarriers() {
		int bandWidth = 0;
		switch (operationMode) {
			case 6:
				bandWidth = 2700;
				break;
			case 7:
			case 8:
				bandWidth = 2500;
				break;
			case 9:
				bandWidth = 2250;
				break;
			case 10:
				bandWidth = 3200;
				break;
			case 11:
			case 12:
				bandWidth = 2400;
				break;
			case 13:
				bandWidth = 1600;
				break;
		}
		bandWidth = ((bandWidth + 99) / 100) * 100;
		// keep all tones below the Nyquist frequency, and for real output also 50 Hz above zero,
		// as the decoder's DC blocker and Hilbert transform remove the lowest frequencies
		maxCarrierFrequency = (sampleRate - bandWidth) / 2;
		if (!ultrasonicEnabled)
			maxCarrierFrequency = Math.min(maxCarrierFrequency, 3000);
		minCarrierFrequency = channelSelect == 4 ? -maxCarrierFrequency : bandWidth / 2 + 50;
		if (carrierFrequency < minCarrierFrequency || carrierFrequency > maxCarrierFrequency)
			carrierFrequency = Math.min(Math.max(1500, minCarrierFrequency), maxCarrierFrequency);
		binding.carrier.setDisplayedValues(null);
		binding.carrier.setMaxValue((maxCarrierFrequency - minCarrierFrequency) / 50);
		binding.carrier.setValue((carrierFrequency - minCarrierFrequency) / 50);
		binding.carrier.setDisplayedValues(carrierValues());
		setInputType(binding.carrier, InputType.TYPE_CLASS_NUMBER);
	}

	private final AdapterView.OnItemSelectedListener modeListener = new AdapterView.OnItemSelectedListener() {
		@Override
		public void onItemSelected(AdapterView<?> adapterView, View view, int i, long l) {
			operationMode = i + 6;
			updateCarriers();
		}

		@Override
		public void onNothingSelected(AdapterView<?> adapterView) {

		}
	};

	private void doneRecoding() {
		binding.format.setEnabled(true);
		binding.pixels.setEnabled(true);
		binding.chunks.setEnabled(true);
		binding.mode.setEnabled(true);
		binding.carrier.setEnabled(true);
		binding.call.setEnabled(true);
		updateCompressionMethodButton(false);
		int icon = R.drawable.outline_send_24;
		if (!payloadOkay)
			icon = R.drawable.outline_disc_full_24;
		if (!encoderOkay)
			icon = R.drawable.outline_error_outline_24;
		menu.findItem(R.id.action_encode).setIcon(icon);
		menu.findItem(R.id.action_encode).setEnabled(payloadOkay && encoderOkay);
	}

	private void busyRecoding() {
		binding.format.setEnabled(false);
		binding.pixels.setEnabled(false);
		binding.mode.setEnabled(false);
		binding.carrier.setEnabled(false);
		binding.call.setEnabled(false);
		binding.lossy.setEnabled(false);
		menu.findItem(R.id.action_encode).setIcon(R.drawable.outline_sync_24);
		menu.findItem(R.id.action_encode).setEnabled(false);
	}

	private void busySending() {
		binding.format.setEnabled(false);
		binding.pixels.setEnabled(false);
		binding.mode.setEnabled(false);
		binding.carrier.setEnabled(false);
		binding.call.setEnabled(false);
		binding.lossy.setEnabled(false);
		menu.findItem(R.id.action_encode).setIcon(R.drawable.outline_cancel_24);
	}

	private void doneSending() {
		chunksLeft = 0;
		setTitle(R.string.app_name);
		menu.findItem(R.id.action_encode).setEnabled(false);
		handler.postDelayed(() -> {
			binding.format.setEnabled(doRecode);
			binding.pixels.setEnabled(doRecode);
			binding.chunks.setEnabled(doRecode || receivedPhoto != null);
			binding.mode.setEnabled(true);
			binding.carrier.setEnabled(true);
			binding.call.setEnabled(true);
			updateCompressionMethodButton(false);
			menu.findItem(R.id.action_encode).setIcon(R.drawable.outline_send_24);
			menu.findItem(R.id.action_encode).setEnabled(true);
		}, 1000);
	}

	private void enableRecoding(boolean enable) {
		binding.format.setEnabled(enable);
		binding.pixels.setEnabled(enable);
		binding.chunks.setEnabled(enable || receivedPhoto != null);
		updatePixelsVisibility();
		if (enable)
			updateCompressionMethodButton(false);
		else
			binding.lossy.setEnabled(false);
		doRecode = enable;
		payloadOkay = !enable;
	}

	@Override
	protected void onSaveInstanceState(@NonNull Bundle state) {
		state.putInt("nightMode", AppCompatDelegate.getDefaultNightMode());
		state.putInt("sampleRate", sampleRate);
		state.putInt("channelSelect", channelSelect);
		state.putInt("operationMode", operationMode);
		state.putInt("carrierFrequency", carrierFrequency);
		state.putInt("noiseSymbols", noiseSymbols);
		state.putString("callSign", callSign);
		state.putString("imageFormat", imageFormat);
		state.putString("pixelCount", pixelCount);
		state.putInt("chunkCount", chunkCount);
		state.putBoolean("lossyCompression", lossyCompression);
		state.putBoolean("fancyHeader", fancyHeader);
		super.onSaveInstanceState(state);
	}

	private void storeSettings() {
		SharedPreferences pref = getPreferences(Context.MODE_PRIVATE);
		SharedPreferences.Editor edit = pref.edit();
		edit.putInt("nightMode", AppCompatDelegate.getDefaultNightMode());
		edit.putInt("sampleRate", sampleRate);
		edit.putInt("channelSelect", channelSelect);
		edit.putInt("operationMode", operationMode);
		edit.putInt("carrierFrequency", carrierFrequency);
		edit.putInt("noiseSymbols", noiseSymbols);
		edit.putString("callSign", callSign);
		edit.putString("imageFormat", imageFormat);
		edit.putString("pixelCount", pixelCount);
		edit.putInt("chunkCount", chunkCount);
		edit.putBoolean("lossyCompression", lossyCompression);
		edit.putBoolean("fancyHeader", fancyHeader);
		edit.apply();
	}

	@Override
	protected void onCreate(Bundle state) {
		final int defaultSampleRate = 8000;
		final int defaultChannelSelect = 0;
		final int defaultOperationMode = 11;
		final int defaultCarrierFrequency = 1700;
		final int defaultNoiseSymbols = 6;
		final String defaultCallSign = "ANONYMOUS";
		final String defaultImageFormat = "WebP";
		final String defaultPixelCount = "64K";
		final int defaultChunkCount = 1;
		final boolean defaultLossyCompression = true;
		final boolean defaultFancyHeader = true;
		if (state == null) {
			SharedPreferences pref = getPreferences(Context.MODE_PRIVATE);
			AppCompatDelegate.setDefaultNightMode(pref.getInt("nightMode", AppCompatDelegate.getDefaultNightMode()));
			sampleRate = pref.getInt("sampleRate", defaultSampleRate);
			channelSelect = pref.getInt("channelSelect", defaultChannelSelect);
			operationMode = pref.getInt("operationMode", defaultOperationMode);
			carrierFrequency = pref.getInt("carrierFrequency", defaultCarrierFrequency);
			noiseSymbols = pref.getInt("noiseSymbols", defaultNoiseSymbols);
			callSign = pref.getString("callSign", defaultCallSign);
			imageFormat = pref.getString("imageFormat", defaultImageFormat);
			pixelCount = pref.getString("pixelCount", defaultPixelCount);
			chunkCount = pref.getInt("chunkCount", defaultChunkCount);
			lossyCompression = pref.getBoolean("lossyCompression", defaultLossyCompression);
			fancyHeader = pref.getBoolean("fancyHeader", defaultFancyHeader);
		} else {
			AppCompatDelegate.setDefaultNightMode(state.getInt("nightMode", AppCompatDelegate.getDefaultNightMode()));
			sampleRate = state.getInt("sampleRate", defaultSampleRate);
			channelSelect = state.getInt("channelSelect", defaultChannelSelect);
			operationMode = state.getInt("operationMode", defaultOperationMode);
			carrierFrequency = state.getInt("carrierFrequency", defaultCarrierFrequency);
			noiseSymbols = state.getInt("noiseSymbols", defaultNoiseSymbols);
			callSign = state.getString("callSign", defaultCallSign);
			imageFormat = state.getString("imageFormat", defaultImageFormat);
			pixelCount = state.getString("pixelCount", defaultPixelCount);
			chunkCount = state.getInt("chunkCount", defaultChunkCount);
			lossyCompression = state.getBoolean("lossyCompression", defaultLossyCompression);
			fancyHeader = state.getBoolean("fancyHeader", defaultFancyHeader);
		}
		ultrasonicEnabled = Math.abs(carrierFrequency) > 3000;
		super.onCreate(state);
		EdgeToEdge.enable(this);
		binding = ActivityMainBinding.inflate(getLayoutInflater());
		setContentView(binding.getRoot());
		changeLayoutOrientation(getResources().getConfiguration());

		ArrayAdapter<CharSequence> formatAdapter = ArrayAdapter.createFromResource(this, R.array.image_types, android.R.layout.simple_spinner_item);
		formatAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
		binding.format.setAdapter(formatAdapter);
		binding.format.setSelection(formatAdapter.getPosition(imageFormat), false);
		binding.format.setOnItemSelectedListener(formatListener);

		ArrayAdapter<CharSequence> pixelsAdapter = ArrayAdapter.createFromResource(this, R.array.pixel_count, android.R.layout.simple_spinner_item);
		pixelsAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
		binding.pixels.setAdapter(pixelsAdapter);
		binding.pixels.setSelection(pixelsAdapter.getPosition(pixelCount), false);
		binding.pixels.setOnItemSelectedListener(pixelsListener);

		ArrayAdapter<CharSequence> chunksAdapter = ArrayAdapter.createFromResource(this, R.array.chunk_count, android.R.layout.simple_spinner_item);
		chunksAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
		binding.chunks.setAdapter(chunksAdapter);
		binding.chunks.setSelection(chunkCount - 1, false);
		binding.chunks.setOnItemSelectedListener(chunksListener);

		ArrayAdapter<CharSequence> modeAdapter = ArrayAdapter.createFromResource(this, R.array.operation_modes, android.R.layout.simple_spinner_item);
		modeAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
		binding.mode.setAdapter(modeAdapter);
		binding.mode.setOnItemSelectedListener(modeListener);
		binding.mode.setSelection(operationMode - 6, false);

		binding.carrier.setMinValue(0);
		updateCarriers();
		binding.carrier.setOnValueChangedListener((numberPicker, oldVal, newVal) -> carrierFrequency = newVal * 50 + minCarrierFrequency);

		binding.call.setText(callSign);
		binding.call.addTextChangedListener(callListener);

		updateCompressionMethodButton(false);
		updatePixelsVisibility();

		initAudioTrack();

		InputStream stream = openStream(getIntent());
		if (stream != null)
			sourceBitmap = decodeStream(stream);
		if (stream == null || sourceBitmap == null) {
			stream = getResources().openRawResource(R.raw.smpte_color_bars);
			payload = new byte[payloadSize];
			try {
				int size = stream.available();
				if (size == 0 || size > payloadSize || size != stream.read(payload, 0, size))
					System.exit(0);
				for (int i = size; i < payloadSize; ++i)
					payload[i] = 0;
			} catch (IOException ignore) {
				System.exit(0);
			}
			enableRecoding(false);
			sourceBitmap = BitmapFactory.decodeByteArray(payload, 0, payload.length);
		}
		sourceBitmap.setHasAlpha(false);
		binding.image.setImageBitmap(sourceBitmap);
		handler = new Handler(getMainLooper());
	}

	private final Runnable finishCreate = () -> recode(true);

	private void setSampleRate(int newSampleRate) {
		if (audioTrack.getPlayState() == AudioTrack.PLAYSTATE_PLAYING)
			return;
		if (sampleRate == newSampleRate)
			return;
		sampleRate = newSampleRate;
		updateSampleRateMenu();
		updateCarriers();
		initAudioTrack();
		initEncoder();
	}

	private void updateSampleRateMenu() {
		switch (sampleRate) {
			case 8000:
				menu.findItem(R.id.action_set_rate_8000).setChecked(true);
				break;
			case 16000:
				menu.findItem(R.id.action_set_rate_16000).setChecked(true);
				break;
			case 32000:
				menu.findItem(R.id.action_set_rate_32000).setChecked(true);
				break;
			case 44100:
				menu.findItem(R.id.action_set_rate_44100).setChecked(true);
				break;
			case 48000:
				menu.findItem(R.id.action_set_rate_48000).setChecked(true);
				break;
		}
	}

	private void setNoiseSymbols(int newNoiseSymbols) {
		if (noiseSymbols == newNoiseSymbols)
			return;
		noiseSymbols = newNoiseSymbols;
		updateNoiseSymbolsMenu();
	}

	private void updateNoiseSymbolsMenu() {
		switch (noiseSymbols) {
			case 0:
				menu.findItem(R.id.action_disable_noise).setChecked(true);
				break;
			case 1:
				menu.findItem(R.id.action_set_noise_quarter_second).setChecked(true);
				break;
			case 3:
				menu.findItem(R.id.action_set_noise_half_second).setChecked(true);
				break;
			case 6:
				menu.findItem(R.id.action_set_noise_one_second).setChecked(true);
				break;
			case 11:
				menu.findItem(R.id.action_set_noise_two_seconds).setChecked(true);
				break;
			case 22:
				menu.findItem(R.id.action_set_noise_four_seconds).setChecked(true);
				break;
		}
	}

	private void setFancyHeader(boolean newFancyHeader) {
		if (fancyHeader == newFancyHeader)
			return;
		fancyHeader = newFancyHeader;
		updateFancyHeaderMenu();
	}

	private void updateFancyHeaderMenu() {
		if (fancyHeader)
			menu.findItem(R.id.action_enable_fancy_header).setChecked(true);
		else
			menu.findItem(R.id.action_disable_fancy_header).setChecked(true);
	}

	private void setChannelSelect(int newChannelSelect) {
		if (audioTrack.getPlayState() == AudioTrack.PLAYSTATE_PLAYING)
			return;
		if (channelSelect == newChannelSelect)
			return;
		channelSelect = newChannelSelect;
		updateChannelSelectMenu();
		updateCarriers();
		initAudioTrack();
	}

	private void updateChannelSelectMenu() {
		switch (channelSelect) {
			case 0:
				menu.findItem(R.id.action_set_channel_default).setChecked(true);
				break;
			case 1:
				menu.findItem(R.id.action_set_channel_first).setChecked(true);
				break;
			case 2:
				menu.findItem(R.id.action_set_channel_second).setChecked(true);
				break;
			case 4:
				menu.findItem(R.id.action_set_channel_analytic).setChecked(true);
				break;
		}
	}

	private void updatePixelsVisibility() {
		boolean photo = receivedPhoto != null || imageFormat.equals("PHOTO");
		binding.pixelsLabel.setVisibility(photo ? View.GONE : View.VISIBLE);
		binding.pixels.setVisibility(photo ? View.GONE : View.VISIBLE);
		binding.chunksLabel.setVisibility(photo ? View.VISIBLE : View.GONE);
		binding.chunks.setVisibility(photo ? View.VISIBLE : View.GONE);
	}

	private void updateCompressionMethodButton(boolean formatChanged) {
		binding.lossy.setOnCheckedChangeListener(null);
		switch (imageFormat) {
			case "JPEG":
			case "PHOTO":
				binding.lossy.setChecked(true);
				binding.lossy.setEnabled(false);
				lossyCompression = true;
				break;
			case "PNG":
				binding.lossy.setChecked(false);
				binding.lossy.setEnabled(false);
				lossyCompression = false;
				break;
			case "WebP":
				if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q)
					lossyCompression = true;
				if (formatChanged)
					lossyCompression = true;
				binding.lossy.setChecked(lossyCompression);
				binding.lossy.setEnabled(doRecode && Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q);
				break;
		}
		binding.lossy.setOnCheckedChangeListener(lossyListener);
	}

	@Override
	public boolean onCreateOptionsMenu(Menu menu) {
		getMenuInflater().inflate(R.menu.menu_main, menu);
		this.menu = menu;
		initEncoder();
		updateSampleRateMenu();
		updateChannelSelectMenu();
		updateNoiseSymbolsMenu();
		updateFancyHeaderMenu();
		if (doRecode) {
			busyRecoding();
			handler.postDelayed(finishCreate, 1000);
		}
		return true;
	}

	@Override
	public boolean onOptionsItemSelected(MenuItem item) {
		int id = item.getItemId();
		if (id == R.id.action_ping) {
			chunksLeft = 0;
			configureEncoder(null, callTerm(), 0, carrierFrequency, noiseSymbols, fancyHeader, false);
			if (audioTrack.getPlayState() != AudioTrack.PLAYSTATE_PLAYING)
				startSending();
			return true;
		}
		if (id == R.id.action_encode) {
			if (audioTrack.getPlayState() == AudioTrack.PLAYSTATE_PLAYING) {
				audioTrack.stop();
				doneSending();
			} else {
				if (sendingPayload != payload) {
					sendingPayload = payload;
					sendingChunks = payload.length > payloadSize ? (payload.length + chunkSize - 1) / chunkSize : 1;
					sentChunks.clear();
				}
				chunksLeft = chunksToSend();
				if (configureChunk())
					startSending();
			}
			return true;
		}
		if (id == R.id.action_set_rate_8000) {
			setSampleRate(8000);
			return true;
		}
		if (id == R.id.action_set_rate_16000) {
			setSampleRate(16000);
			return true;
		}
		if (id == R.id.action_set_rate_32000) {
			setSampleRate(32000);
			return true;
		}
		if (id == R.id.action_set_rate_44100) {
			setSampleRate(44100);
			return true;
		}
		if (id == R.id.action_set_rate_48000) {
			setSampleRate(48000);
			return true;
		}
		if (id == R.id.action_set_channel_default) {
			setChannelSelect(0);
			return true;
		}
		if (id == R.id.action_set_channel_first) {
			setChannelSelect(1);
			return true;
		}
		if (id == R.id.action_set_channel_second) {
			setChannelSelect(2);
			return true;
		}
		if (id == R.id.action_set_channel_analytic) {
			setChannelSelect(4);
			return true;
		}
		if (id == R.id.action_disable_noise) {
			setNoiseSymbols(0);
			return true;
		}
		if (id == R.id.action_set_noise_quarter_second) {
			setNoiseSymbols(1);
			return true;
		}
		if (id == R.id.action_set_noise_half_second) {
			setNoiseSymbols(3);
			return true;
		}
		if (id == R.id.action_set_noise_one_second) {
			setNoiseSymbols(6);
			return true;
		}
		if (id == R.id.action_set_noise_two_seconds) {
			setNoiseSymbols(11);
			return true;
		}
		if (id == R.id.action_set_noise_four_seconds) {
			setNoiseSymbols(22);
			return true;
		}
		if (id == R.id.action_enable_fancy_header) {
			setFancyHeader(true);
			return true;
		}
		if (id == R.id.action_disable_fancy_header) {
			setFancyHeader(false);
			return true;
		}
		if (id == R.id.action_enable_night_mode) {
			AppCompatDelegate.setDefaultNightMode(AppCompatDelegate.MODE_NIGHT_YES);
			return true;
		}
		if (id == R.id.action_disable_night_mode) {
			AppCompatDelegate.setDefaultNightMode(AppCompatDelegate.MODE_NIGHT_NO);
			return true;
		}
		if (id == R.id.action_force_quit) {
			forcedQuit();
			return true;
		}
		if (id == R.id.action_enable_ultrasonic) {
			enableUltrasonic();
			return true;
		}
		if (id == R.id.action_privacy_policy) {
			showTextPage(getString(R.string.privacy_policy), getString(R.string.privacy_policy_text));
			return true;
		}
		if (id == R.id.action_about) {
			showTextPage(getString(R.string.about), getString(R.string.about_text, getVersionString()));
			return true;
		}
		return super.onOptionsItemSelected(item);
	}

	@Nullable
	private String getVersionString() {
		String version;
		try {
			PackageInfo packageInfo = getPackageManager().getPackageInfo(getPackageName(), 0);
			version = packageInfo.versionName;
		} catch (PackageManager.NameNotFoundException ignored) {
			version = "N/A";
		}
		return version;
	}

	private void forcedQuit() {
		AlertDialog.Builder builder = new AlertDialog.Builder(this, R.style.Theme_AlertDialog);
		builder.setTitle(R.string.force_quit)
			.setMessage(R.string.force_quit_prompt)
			.setPositiveButton(R.string.quit, (dialog, which) -> {
				storeSettings();
				System.exit(0);
			})
			.setNegativeButton(R.string.cancel, null)
			.show();
	}

	private void enableUltrasonic() {
		AlertDialog.Builder builder = new AlertDialog.Builder(this, R.style.Theme_AlertDialog);
		builder.setTitle(R.string.enable_ultrasonic)
			.setMessage(R.string.enable_ultrasonic_prompt)
			.setPositiveButton(R.string.enable, (dialogInterface, i) -> {
				ultrasonicEnabled = true;
				updateCarriers();
			})
			.setNegativeButton(R.string.disable, (dialogInterface, i) -> {
				ultrasonicEnabled = false;
				updateCarriers();
			})
			.show();
	}

	// Any sendingChunks different chunks are enough to recover the picture,
	// so send one more than needed, to make up for a lost one.
	private int chunksToSend() {
		return sendingChunks > 1 ? sendingChunks + 1 : 1;
	}

	// Random, so chunks sent after a restart or by other stations most likely differ,
	// but never the same again for this picture, until there are no others left.
	private int nextChunk() {
		int count = 65536 - sendingChunks;
		if (sentChunks.size() >= count)
			sentChunks.clear();
		int ident;
		do {
			ident = sendingChunks + random.nextInt(count);
		} while (!sentChunks.add(ident));
		return ident;
	}

	// Sending again continues with new chunks, to make up for more lost ones.
	private boolean configureChunk() {
		if (chunksLeft < 1)
			return false;
		byte[] data = sendingPayload;
		if (sendingChunks > 1) {
			data = encodeChunk(sendingPayload, sendingChunks, nextChunk());
			if (data == null)
				return false;
			int number = chunksToSend() - chunksLeft + 1;
			setTitle(getString(R.string.app_name) + " " + number + "/" + chunksToSend());
		}
		// the chunks follow each other seamlessly, with the noise before the first and the fancy header after the last
		boolean first = chunksLeft == chunksToSend();
		--chunksLeft;
		boolean last = chunksLeft == 0;
		configureEncoder(data, callTerm(), operationMode, carrierFrequency, first ? noiseSymbols : 0, last && fancyHeader, !last);
		return true;
	}

	private void startSending() {
		busySending();
		for (int i = 0; i < 5; ++i) {
			produceEncoder(audioBuffer, channelSelect);
			audioTrack.write(audioBuffer, 0, audioBuffer.length);
		}
		audioTrack.play();
	}

	private void showTextPage(String title, String message) {
		AlertDialog.Builder builder = new AlertDialog.Builder(this, R.style.Theme_AlertDialog);
		builder.setNeutralButton(R.string.close, null);
		builder.setTitle(title);
		builder.setMessage(message);
		builder.show();
	}

	@Override
	protected void onPause() {
		storeSettings();
		super.onPause();
	}

	@Override
	protected void onDestroy() {
		audioTrack.stop();
		destroyEncoder();
		executor.shutdownNow();
		super.onDestroy();
	}
}
