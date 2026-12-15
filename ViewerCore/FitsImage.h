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

#pragma once

#include <string>
#include <valarray>
#include <vector>

#include "fitsio.h"

#include "ImageDim.h"


// One card of the header. All text is UTF-8.
struct HeaderEntry {
	std::string key;
	std::string value;
	std::string comment;
};


// A file mapped into memory, read only. cfitsio opens files by a narrow path,
// which cannot name every file on Windows, so it is given the mapped bytes.
//
// cfitsio reads whole blocks of 2880 bytes. A file that does not end with a
// whole block is copied instead, and filled up with zeros, so that reading its
// last block stays inside the memory.
class MappedFile {
public:
	explicit MappedFile(const wchar_t* path);
	~MappedFile();
	MappedFile(const MappedFile&) = delete;
	MappedFile& operator=(const MappedFile&) = delete;

	// cfitsio keeps the addresses of these two for as long as the file is open.
	void* data = nullptr;
	size_t size = 0;

private:
	void* _view = nullptr;
	std::vector<char> _padded;
};


class FitsImage {
public:
	// Never throws because of what is in the file. If no image can be read,
	// the output size is 0 x 0, and the header holds what could be read.
	explicit FitsImage(const wchar_t* path);
	~FitsImage();
	FitsImage(const FitsImage&) = delete;
	FitsImage& operator=(const FitsImage&) = delete;

	ImageDim outputDim() const { return _outDim; }
	const std::vector<HeaderEntry>& header() const { return _header; }

	// Renders the image into pixData, which holds nx * ny * nc bytes.
	bool render(unsigned char* pixData);

private:
	void readHeader(fitsfile* fptr, bool inherited);
	void readImageHduHeader();
	bool isImageDataComplete();
	void readImageParameters();
	const std::string* headerValue(const char* key) const;
	int headerInt(const char* key) const;

	template <typename T> bool readPixels(int fitsType, std::vector<long>& firstPixel, T* dst);
	template <typename T> void renderSamples(std::valarray<T>& samples, int depth, unsigned char* pixData);

	MappedFile _file;
	fitsfile* _fptr = nullptr;
	std::vector<HeaderEntry> _header;
	ImageDim _inDim{};
	ImageDim _outDim{};
	int _naxis = 0;
	std::string _bayer;             // the pattern at the first pixel of the file, or empty
	bool _isTopDown = true;
	bool _isScaled = false;
	bool _readsAsUnsignedShort = false;
	bool _readsAsSignedShort = false;
};


// The functions the plugin calls. No C++ exception leaves them, and neither
// do the errors Windows raises when a mapped file can no longer be read, for
// example because a network drive went away, or when cfitsio divides by zero.
extern "C" {
	// Returns NULL if the file cannot be opened as FITS.
	__declspec(dllexport) FitsImage* FitsImageCreate(const wchar_t* path);

	// 0 x 0 if the file holds no image that can be shown.
	__declspec(dllexport) ImageDim FitsImageGetOutputDim(const FitsImage* fits);

	// Returns 1 if the image was rendered into data, and 0 if not.
	__declspec(dllexport) int FitsImageGetPixData(FitsImage* fits, unsigned char* data);

	// Writes the header as UTF-8 and returns its size in bytes. Writes nothing
	// if buffer is NULL or smaller than that. Each card ends with '\x1e', and
	// its key, value and comment are separated by '\x1f'.
	__declspec(dllexport) int FitsImageGetHeader(const FitsImage* fits, char* buffer, int bufferSize);

	__declspec(dllexport) void FitsImageDestroy(FitsImage* fits);
}
