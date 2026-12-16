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

// Super-pixel debayering, kept in step with the Mac version of QuickFITS.

#ifndef debayer_h
#define debayer_h

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <valarray>

#include <ppl.h>


inline bool isBayerPattern(const std::string& pattern) {
	return pattern == "RGGB" || pattern == "BGGR" || pattern == "GRBG" || pattern == "GBRG";
}


// Returns the pattern of the 2x2 block at the first pixel of the file.
//
// BAYERPAT names the pattern at the top left of the image as it is shown. In a
// BOTTOM-UP file the first row stored is the bottom one. That row starts with
// the second row of the pattern if the image has an even number of rows, and
// with the first if it has an odd number. XBAYROFF and YBAYROFF then shift the
// pattern by columns and rows. Siril follows the same rules.
inline std::string bayerPatternInFileOrder(std::string pattern, bool isTopDown, int height,
                                           int xOffset, int yOffset) {
	if (!isBayerPattern(pattern)) {
		return "";
	}
	const bool flipped = !isTopDown && height % 2 == 0;
	if (flipped != (yOffset % 2 != 0)) {
		std::swap(pattern[0], pattern[2]);
		std::swap(pattern[1], pattern[3]);
	}
	if (xOffset % 2 != 0) {
		std::swap(pattern[0], pattern[1]);
		std::swap(pattern[2], pattern[3]);
	}
	return pattern;
}


// Makes one colour pixel from each 2x2 block of the mosaic. newbuf holds three
// planes of (width / 2) x (height / 2) pixels: red, green, blue. An odd last
// row or column is left out.
template <typename T>
void super_pixel(const std::valarray<T>& buf, std::valarray<T>& newbuf, int width, int height,
                 const std::string& pattern) {
	// Indexes into block[] below: cur, right, down, down_right.
	int red, greenA, greenB, blue;
	if (pattern == "RGGB")      { red = 0; greenA = 1; greenB = 2; blue = 3; }
	else if (pattern == "BGGR") { red = 3; greenA = 1; greenB = 2; blue = 0; }
	else if (pattern == "GBRG") { red = 2; greenA = 0; greenB = 3; blue = 1; }
	else if (pattern == "GRBG") { red = 1; greenA = 0; greenB = 3; blue = 2; }
	else throw std::invalid_argument("Unsupported Bayer pattern: " + pattern);

	const int outWidth = width / 2;
	const int outHeight = height / 2;
	if (outWidth <= 0 || outHeight <= 0) {
		return;
	}
	const size_t outPlaneSize = (size_t)outWidth * outHeight;
	const T* src = &buf[0];
	T* dst = &newbuf[0];

	concurrency::parallel_for(0, outHeight, [=](int iout) {
		const T* even = src + (size_t)iout * 2 * width;
		const T* odd = even + width;
		T* out = dst + (size_t)iout * outWidth;
		for (int jout = 0; jout < outWidth; jout++) {
			const int col = 2 * jout;
			const T block[4] = { even[col], even[col + 1], odd[col], odd[col + 1] };
			out[jout] = block[red];
			out[jout + outPlaneSize] = (T)(float)(block[greenA] / 2 + block[greenB] / 2);
			out[jout + outPlaneSize * 2] = block[blue];
		}
	}, concurrency::static_partitioner());
}

#endif /* debayer_h */
