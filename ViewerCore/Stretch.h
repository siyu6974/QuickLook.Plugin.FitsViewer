/*
	QuickFits - FITS file preview plugin for QL-win
	Copyright (C) 2021 Siyu Zhang

	This library is free software; you can redistribute it and/or
	modify it under the terms of the GNU Lesser General Public
	License as published by the Free Software Foundation; either
	version 2.1 of the License, or (at your option) any later version.

	This library is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	Lesser General Public License for more details.

	You should have received a copy of the GNU Lesser General Public
	License along with this library; if not, write to the Free Software
	Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301
	USA
*/

// This file takes inspiration for KStars' auto stretch implementation.
// Kept in step with the Mac version of QuickFITS.

#ifndef Stretch_h
#define Stretch_h

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <valarray>
#include <vector>

#include <ppl.h>

#include "ImageDim.h"


struct StretchParams1Channel
{
	// 64 bits, because it can be larger than any int or long: unsigned 32-bit
	// data goes up to 4294967295.
	int64_t max_input = 65536;

	// Stretch algorithm parameters. The defaults result in no stretch at all.
	double shadows = 0.0;
	double highlights = 1.0;
	double midtones = 0.5;
};

struct StretchParams
{
	StretchParams1Channel channel[3];   // grey or red, green, blue
};


// False for NaN, which float frames use for blank pixels, and for infinity.
// Integer samples are always finite.
template <typename T>
static inline bool isFiniteSample(T) { return true; }
static inline bool isFiniteSample(float v) { return std::isfinite(v); }


// Histogram based median finding. Zero value is ignored, and so are samples
// that are not finite.
template <typename T>
T median(const std::valarray<T>& data)
{
	const size_t size = data.size();
	size_t first = 0;
	while (first < size && !isFiniteSample(data[first])) {
		first++;
	}
	if (first == size) {
		return 0;
	}

	T minVal = data[first];
	T maxVal = data[first];
	size_t nonZeroCount = size - first;
	for (size_t i = first + 1; i < size; ++i) {
		const T sample = data[i];
		if (sample == 0 || !isFiniteSample(sample)) {
			nonZeroCount--;
			continue;
		}
		minVal = std::min(minVal, sample);
		maxVal = std::max(maxVal, sample);
	}

	if (minVal == maxVal) {
		return minVal;
	}

	const size_t histoSize = std::min<size_t>(65536, nonZeroCount);
	const float scale = (histoSize - 1) / (static_cast<float>(maxVal) - static_cast<float>(minVal));
	if (!(scale > 0)) {
		return minVal;   // the range is too large for a float
	}

	std::vector<uint32_t> histo(histoSize, 0);
	for (size_t i = first; i < size; ++i) {
		const T sample = data[i];
		if (sample == 0 || !isFiniteSample(sample)) continue;
		const size_t bin = static_cast<size_t>(scale * (sample - minVal));
		histo[std::min(bin, histoSize - 1)]++;
	}

	const size_t medianIdx = nonZeroCount / 2;
	size_t count = 0;
	size_t k = 0;
	while (count < medianIdx && k < histoSize) {
		count += histo[k++];
	}

	T medianOut;
	if (k > 0) {
		const size_t count_ = count - histo[k - 1];
		const float c0 = static_cast<float>(count - medianIdx);
		const float c1 = static_cast<float>(medianIdx - count_);
		medianOut = static_cast<T>((c1 * k + c0 * (k - 1)) / (c0 + c1));
	}
	else {
		medianOut = static_cast<T>(k);
	}

	// Convert back to original range
	medianOut = static_cast<T>(medianOut / scale);
	medianOut = static_cast<T>(medianOut + static_cast<float>(minVal));
	return medianOut;
}


// See section 8.5.7 in https://pixinsight.com/doc/docs/XISF-1.0-spec/XISF-1.0-spec.html
template <typename T>
void computeParamsOneChannel(const std::valarray<T>& buffer, size_t offset, StretchParams1Channel& params,
                             int64_t inputRange, size_t nbPix) {
	// Find the median sample.
	constexpr size_t maxSamples = 500000;
	const size_t sampleBy = nbPix < maxSamples ? 1 : nbPix / maxSamples;
	const size_t numSamples = nbPix / sampleBy;
	std::valarray<T> samples = buffer[std::slice(offset, numSamples, sampleBy)];
	const T medianSample = median(samples);

	// Find the Median deviation: 1.4826 * median of abs(sample[i] - median).
	// Can't use abs because of unsigned value substraction. A NaN sample gives
	// a NaN deviation, which median() skips.
	auto& deviations = samples;
	for (size_t i = 0; i < numSamples; i++) {
		deviations[i] = medianSample > samples[i] ? medianSample - samples[i] : samples[i] - medianSample;
	}

	// The largest value the data can hold: inputRange - 1, or 1 for data
	// scaled to 0..1.
	params.max_input = inputRange > 1 ? inputRange - 1 : inputRange;

	// Shift everything to 0 -> 1.0.
	const double medDev = median(deviations);
	const double normalizedMedian = medianSample / static_cast<float>(inputRange);
	const double MADN = 1.4826 * medDev / static_cast<float>(inputRange);
	const bool upperHalf = normalizedMedian > 0.5;
	const double shadows = (upperHalf || MADN == 0) ? 0.0 :
		fmin(1.0, fmax(0.0, (normalizedMedian + -2.8 * MADN)));
	const double highlights = (!upperHalf || MADN == 0) ? 1.0 :
		fmin(1.0, fmax(0.0, (normalizedMedian - -2.8 * MADN)));
	double X, M;
	constexpr double B = 0.25;
	if (!upperHalf) {
		X = normalizedMedian - shadows;
		M = B;
	}
	else {
		X = B;
		M = highlights - normalizedMedian;
	}
	double midtones;
	if (X == 0) midtones = 0.0;
	else if (X == M) midtones = 0.5;
	else if (X == 1) midtones = 1.0;
	else midtones = ((M - 1) * X) / ((2 * M - 1) * X - M);

	params.shadows = shadows;
	params.highlights = highlights;
	params.midtones = midtones;
}


// Returns the input range for the stretch, from the largest of all samples: 1,
// 256 or 65536, or ceil(max) + 1 above 65535.
//
// Every sample is checked, not a strided subset as for the median, because a
// subset can miss the brightest pixels, which then clip to white.
template <typename T>
int64_t measureInputRange(const std::valarray<T>& buffer)
{
	double currentMax = 0;
	for (size_t i = 0; i < buffer.size(); i++) {
		const double sample = static_cast<double>(buffer[i]);
		if (sample > currentMax && isFiniteSample(buffer[i])) {
			currentMax = sample;
		}
	}

	if (currentMax > 65535) {
		// Above 16 bits, use the real maximum so brighter pixels do not clip
		// to white. Float data can be larger than any integer type.
		const double capped = std::min(currentMax, static_cast<double>(1LL << 62));
		return static_cast<int64_t>(std::ceil(capped)) + 1;
	}
	if (currentMax > 255) {
		return 65536;
	}
	if (currentMax > 1) {
		return 256;
	}
	return 1;
}


template <typename T>
int64_t getRange(int bitdepth, const std::valarray<T>& buffer) {
	// 8- and 16-bit integers use their full range.
	if (bitdepth == 8 || bitdepth == 16) {
		return 1LL << bitdepth;
	}
	// Other depths, including 32-bit integers and float, are measured. A fixed
	// 65536 would clip anything brighter to white.
	return measureInputRange(buffer);
}


template <typename T>
void computeParamsAllChannels(const std::valarray<T>& buffer, StretchParams& params, int inDepth,
                              const ImageDim& outDim) {
	const size_t nbPixPerPlane = (size_t)outDim.nx * outDim.ny;

	// All channels share one input range, taken over all of them. A range
	// from the first plane alone would clip a brighter plane, and a shared
	// range keeps the colour balance.
	const int64_t inputRange = getRange(inDepth, buffer);

	concurrency::parallel_for(0, outDim.nc, [&](int ch) {
		computeParamsOneChannel(buffer, nbPixPerPlane * ch, params.channel[ch], inputRange, nbPixPerPlane);
	});
}


// The 8-bit curve of one channel. Constants are worked out once.
template <typename T>
class StretchCurve {
	double midtones, k1, k2;
	T nativeShadows, nativeHighlights;
	std::vector<uint8_t> lut;

public:
	explicit StretchCurve(const StretchParams1Channel& params) {
		constexpr int maxOutput = 255;
		const double maxInput = static_cast<double>(params.max_input);
		midtones = params.midtones;
		// hightlights - shadows, protecting for divide-by-0, in a 0->1.0 scale.
		const double hsRangeFactor = params.highlights == params.shadows ? 1.0 : 1.0 / (params.highlights - params.shadows);
		// Shadow and highlight values translated to the ADU scale.
		nativeShadows = static_cast<T>(params.shadows * maxInput);
		nativeHighlights = static_cast<T>(params.highlights * maxInput);
		k1 = (midtones - 1) * hsRangeFactor * maxOutput / maxInput;
		k2 = ((2 * midtones) - 1) * hsRangeFactor / maxInput;

		if (std::is_same<T, unsigned short>::value) {
			lut.resize(65536);
			for (int i = 0; i < 65536; i++) {
				lut[i] = compute(static_cast<T>(i));
			}
		}
	}

	uint8_t operator()(T input) const {
		return lut.empty() ? compute(input) : lut[static_cast<size_t>(input)];
	}

private:
	uint8_t compute(T input) const {
		// Written as !(>=) rather than < so that NaN, a blank pixel in a float
		// frame, renders black too.
		if (!(input >= nativeShadows)) {
			return 0;
		}
		if (input >= nativeHighlights) {
			return 255;
		}
		const T inputFloored = input - nativeShadows;
		return static_cast<uint8_t>(static_cast<T>((inputFloored * k1) / (inputFloored * k2 - midtones)));
	}
};


// Stretches the planes of buffer into pixData, which holds rows from the top
// with the channels of each pixel side by side. flipVertical turns a buffer
// whose first row is the bottom one the right way up.
template <typename T>
void stretchToInterleaved8(const std::valarray<T>& buffer, const StretchParams& params,
                           const ImageDim& size, bool flipVertical, uint8_t* pixData) {
	const size_t nbPixPerPlane = (size_t)size.nx * size.ny;
	std::vector<StretchCurve<T>> curves;
	for (int ch = 0; ch < size.nc; ch++) {
		curves.emplace_back(params.channel[ch]);
	}

	concurrency::parallel_for(0, size.ny, [&](int row) {
		const int srcRow = flipVertical ? size.ny - row - 1 : row;
		uint8_t* dst = pixData + (size_t)row * size.nx * size.nc;
		for (int ch = 0; ch < size.nc; ch++) {
			const T* src = &buffer[nbPixPerPlane * ch + (size_t)srcRow * size.nx];
			const StretchCurve<T>& curve = curves[ch];
			for (int col = 0; col < size.nx; col++) {
				dst[(size_t)col * size.nc + ch] = curve(src[col]);
			}
		}
	}, concurrency::static_partitioner());
}

#endif /* Stretch_h */
