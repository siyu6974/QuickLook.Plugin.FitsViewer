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

#include "pch.h"

#include <climits>
#include <cstring>
#include <eh.h>
#include <stdexcept>
#include <string>
#include <valarray>

#include "FitsImage.h"
#include "Stretch.h"
#include "debayer.h"
#include "log.h"

using std::string;


MappedFile::MappedFile(const wchar_t* path) {
	// Sharing everything lets other programs write, move or delete the file.
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                          NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) {
		throw std::runtime_error("cannot open the file");
	}
	LARGE_INTEGER fileSize{};
	if (GetFileSizeEx(file, &fileSize) && fileSize.QuadPart > 0 &&
		static_cast<unsigned long long>(fileSize.QuadPart) <= SIZE_MAX) {
		HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
		if (mapping) {
			_view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
			CloseHandle(mapping);
		}
	}
	CloseHandle(file);
	if (!_view) {
		throw std::runtime_error("cannot map the file");
	}
	data = _view;
	size = static_cast<size_t>(fileSize.QuadPart);

	constexpr size_t blockSize = 2880;
	if (size % blockSize != 0) {
		const char* bytes = static_cast<const char*>(_view);
		try {
			_padded.reserve(size + blockSize);
			_padded.assign(bytes, bytes + size);
			_padded.resize((size / blockSize + 1) * blockSize);
		}
		catch (...) {
			UnmapViewOfFile(_view);   // the destructor does not run
			throw;
		}
		UnmapViewOfFile(_view);
		_view = nullptr;
		data = _padded.data();
		size = _padded.size();
	}
}


MappedFile::~MappedFile() {
	if (_view) {
		UnmapViewOfFile(_view);
	}
}


// Converts card text to UTF-8. FITS allows only printable ASCII, but some files
// contain other bytes, such as a Latin-1 degree sign or a UTF-8 name. Text that
// is not valid UTF-8 is taken as Latin-1. Control characters become spaces, so
// that none is taken for a separator by the reader of FitsImageGetHeader.
static string toUtf8(const string& raw) {
	const bool isUtf8 = raw.empty() ||
		MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), NULL, 0) > 0;
	string out;
	for (const char ch : raw) {
		const unsigned char c = static_cast<unsigned char>(ch);
		if (c < 0x20 || c == 0x7f) {
			out.push_back(' ');
		}
		else if (c < 0x80 || isUtf8) {
			out.push_back(ch);
		}
		else {
			out.push_back(static_cast<char>(0xc0 | (c >> 6)));
			out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
		}
	}
	return out;
}


// Removes leading and trailing spaces, which cards use as padding.
static string trimBlanks(const string& s) {
	const size_t first = s.find_first_not_of(' ');
	if (first == string::npos) {
		return string();
	}
	return s.substr(first, s.find_last_not_of(' ') - first + 1);
}


// Parses a quoted FITS string that starts at the opening quote. Removes the
// quotes and trailing spaces, and turns each '' into '. If the value ends with
// '&', meaning a CONTINUE card carries on the value, the '&' is removed and
// endsOpen is set. If end is given, it is set just past the closing quote,
// where a comment may follow.
static string unquoteString(const char* raw, bool& endsOpen, const char** end = nullptr) {
	string out;
	const size_t len = strlen(raw);
	size_t i = (len > 0 && raw[0] == '\'') ? 1 : 0;
	for (; i < len; ++i) {
		if (raw[i] == '\'') {
			if (i + 1 < len && raw[i + 1] == '\'') {
				out.push_back('\'');   // escaped quote, consume both
				++i;
				continue;
			}
			break;                     // closing quote
		}
		out.push_back(raw[i]);
	}
	if (end) {
		*end = raw + (i < len ? i + 1 : len);
	}
	const size_t last = out.find_last_not_of(' ');
	out.erase(last == string::npos ? 0 : last + 1);

	endsOpen = !out.empty() && out.back() == '&';
	if (endsOpen) {
		out.pop_back();
	}
	return out;
}


const string* FitsImage::headerValue(const char* key) const {
	for (const HeaderEntry& entry : _header) {
		if (entry.key == key) {
			return &entry.value;
		}
	}
	return nullptr;
}


// The value of an offset card, which some programs write as 1.0. 0 if the card
// is missing or is not a number.
int FitsImage::headerInt(const char* key) const {
	const string* value = headerValue(key);
	const double number = value ? strtod(value->c_str(), nullptr) : 0.0;
	return number > -1e6 && number < 1e6 ? static_cast<int>(number) : 0;
}


// Adds the cards of the current HDU to _header, in file order.
//
// When inherited is set, the cards come from the primary header of a file
// whose image is in an extension. A card is then added only if the header has
// no card of that name yet, and only if it is metadata (keyword class
// TYP_REFSYS_KEY or later, such as DATE-OBS, OBJECT, HISTORY). Cards that
// describe the primary HDU itself, such as NAXIS, BZERO, EXTNAME or CHECKSUM,
// are left out.
void FitsImage::readHeader(fitsfile* fptr, bool inherited) {
	int status = 0;
	int numKeys = 0;
	int position = 0;
	if (fits_get_hdrpos(fptr, &numKeys, &position, &status)) {
		writeToLogFile("fits_get_hdrpos failed with status " + std::to_string(status));
		return;
	}

	const bool skipHistory = inherited && headerValue("HISTORY");
	const bool skipComments = inherited && headerValue("COMMENT");

	// The entry a CONTINUE card extends: the previous one if its value is a
	// string that ended with '&'. Its value is kept as raw bytes too, because a
	// UTF-8 character can be split across two cards.
	bool isOpen = false;
	size_t openIndex = 0;
	string openBytes;

	for (int iKey = 1; iKey <= numKeys; ++iKey) {
		char name[FLEN_KEYWORD] = { 0 };
		char rawValue[FLEN_VALUE] = { 0 };
		char comment[FLEN_COMMENT] = { 0 };

		status = 0;
		if (fits_read_keyn(fptr, iKey, name, rawValue, comment, &status)) {
			continue;   // unreadable card; skip it rather than abandon the header
		}

		if (strcmp(name, "CONTINUE") == 0) {
			// fits_read_keyn does not return the value of a CONTINUE card, so
			// read the raw card and take the string from it.
			char card[FLEN_CARD] = { 0 };
			int cardStatus = 0;
			if (isOpen && !fits_read_record(fptr, iKey, card, &cardStatus)) {
				if (const char* quote = strchr(card, '\'')) {
					const char* afterValue = nullptr;
					openBytes += unquoteString(quote, isOpen, &afterValue);
					_header[openIndex].value = toUtf8(openBytes);
					// A continued value's comment is on the card that ends the
					// value, not on the first card.
					if (const char* slash = strchr(afterValue, '/')) {
						const string text = trimBlanks(slash + 1);
						if (!text.empty()) {
							_header[openIndex].comment = toUtf8(text);
						}
					}
				}
			}
			continue;
		}

		const bool isHistory = strcmp(name, "HISTORY") == 0;
		const bool isComment = strcmp(name, "COMMENT") == 0;
		const bool isText = isHistory || isComment;
		if (name[0] == '\0' || (!isText && rawValue[0] == '\0')) {
			continue;   // blank card, or a card with no value field
		}

		isOpen = false;
		if ((isHistory && skipHistory) || (isComment && skipComments)) {
			continue;
		}
		const string key = toUtf8(name);
		if (inherited && !isText && (fits_get_keyclass(name) < TYP_REFSYS_KEY || headerValue(key.c_str()))) {
			continue;   // its CONTINUE cards are skipped too, as isOpen is false
		}

		HeaderEntry entry{ key, "", toUtf8(comment) };
		if (rawValue[0] == '\'') {
			openBytes = unquoteString(rawValue, isOpen);
			openIndex = _header.size();
			entry.value = toUtf8(openBytes);
		}
		else {
			// Numbers and logicals are kept exactly as written on the card, so
			// no precision is lost.
			entry.value = toUtf8(trimBlanks(rawValue));
		}
		_header.push_back(entry);
	}
}


// Reads the header of the image HDU, the current one.
//
// A tile-compressed image, as fpack writes to .fz files, is stored in a binary
// table, and the header on disk describes that table. cfitsio can rebuild the
// image's own header from it, so that header is written to a memory file and
// read from there.
void FitsImage::readImageHduHeader() {
	int status = 0;
	if (!fits_is_compressed_image(_fptr, &status)) {
		readHeader(_fptr, false);
		return;
	}
	fitsfile* imageHeader = nullptr;
	status = 0;
	if (fits_create_file(&imageHeader, "mem://", &status) ||
		fits_img_decompress_header(_fptr, imageHeader, &status)) {
		writeToLogFile("could not rebuild the compressed image header, status " + std::to_string(status));
		readHeader(_fptr, false);
	}
	else {
		readHeader(imageHeader, false);
	}
	if (imageHeader) {
		int closeStatus = 0;
		fits_close_file(imageHeader, &closeStatus);
	}
}


// Moves fptr to the HDU whose image is shown, and returns its number: the
// primary HDU if it holds an image with at least two axes, otherwise the first
// such image extension, in file order. cfitsio reports a tile-compressed image
// as an image, and a table as a table. Returns 0, with fptr on the primary HDU,
// if no HDU holds an image.
static int moveToImageHdu(fitsfile* fptr) {
	for (int hdu = 1; ; ++hdu) {
		int hduType = 0;
		int naxis = 0;
		int status = 0;
		if (fits_movabs_hdu(fptr, hdu, &hduType, &status)) {
			break;   // past the last HDU, or an HDU cfitsio cannot read
		}
		if (hduType == IMAGE_HDU && !fits_get_img_dim(fptr, &naxis, &status) && naxis >= 2) {
			return hdu;
		}
	}
	int status = 0;
	fits_movabs_hdu(fptr, 1, NULL, &status);
	return 0;
}


FitsImage::FitsImage(const wchar_t* path) : _file(path) {
	int status = 0;
	if (fits_open_memfile(&_fptr, "image", READONLY, &_file.data, &_file.size, 0, NULL, &status)) {
		throw std::runtime_error("fits_open_memfile failed with status " + std::to_string(status));
	}

	const int imageHdu = moveToImageHdu(_fptr);
	readImageHduHeader();
	if (imageHdu > 1) {
		// The image is in an extension. Many such files keep their metadata in
		// the primary header, so add the cards the image header lacks.
		status = 0;
		if (!fits_movabs_hdu(_fptr, 1, NULL, &status)) {
			readHeader(_fptr, true);
		}
		status = 0;
		if (fits_movabs_hdu(_fptr, imageHdu, NULL, &status)) {
			return;
		}
	}
	if (imageHdu > 0) {
		readImageParameters();
	}
}


FitsImage::~FitsImage() {
	if (_fptr) {
		int status = 0;
		fits_close_file(_fptr, &status);
	}
}


// Whether the file holds all the data the image's header describes. A file that
// is still being copied does not.
//
// This has to be checked before any pixel is read: cfitsio takes the size the
// header gives for the size of a file in memory, and would read past its end.
bool FitsImage::isImageDataComplete() {
	LONGLONG headStart = 0;
	LONGLONG dataStart = 0;
	LONGLONG dataEnd = 0;
	int status = 0;
	return !fits_get_hduaddrll(_fptr, &headStart, &dataStart, &dataEnd, &status) &&
		dataStart >= 0 && dataEnd >= dataStart && static_cast<unsigned long long>(dataEnd) <= _file.size;
}


void FitsImage::readImageParameters() {
	if (!isImageDataComplete()) {
		writeToLogFile("the file is shorter than its header says");
		return;
	}
	int bitpix = 0;
	LONGLONG naxes[3] = { 0, 0, 0 };
	int status = 0;
	if (fits_get_img_paramll(_fptr, 3, &bitpix, &_naxis, naxes, &status) || _naxis < 2) {
		return;
	}
	const int nc = _naxis >= 3 && naxes[2] >= 3 ? 3 : 1;
	// The rendered image has to fit in one .NET array.
	if (naxes[0] < 1 || naxes[1] < 1 || naxes[0] > INT_MAX || naxes[1] > INT_MAX / naxes[0] / nc) {
		return;
	}
	_inDim = { static_cast<int>(naxes[0]), static_cast<int>(naxes[1]), nc, bitpix };

	// cfitsio applies BZERO and BSCALE as it reads, so the type we read into
	// must hold the scaled values. BITPIX=16 data is signed. Unsigned 16-bit
	// data is stored with BZERO=32768 and BSCALE=1, and is read as unsigned
	// short. Plain signed data, with BZERO=0 and BSCALE=1, is read as signed
	// short. Any other pair can give values outside both ranges, or fractions,
	// so that data is read as float.
	double bzero = 0.0;
	double bscale = 1.0;
	status = 0;
	if (fits_read_key(_fptr, TDOUBLE, "BZERO", &bzero, NULL, &status)) {
		bzero = 0.0;
	}
	status = 0;
	if (fits_read_key(_fptr, TDOUBLE, "BSCALE", &bscale, NULL, &status)) {
		bscale = 1.0;
	}
	_isScaled = !(bzero == 0.0 && bscale == 1.0);
	_readsAsUnsignedShort = (bitpix == SHORT_IMG && bzero == 32768.0 && bscale == 1.0);
	_readsAsSignedShort = (bitpix == SHORT_IMG && !_isScaled);

	const string* rowOrder = headerValue("ROWORDER");
	_isTopDown = !(rowOrder && *rowOrder == "BOTTOM-UP");

	const string* bayer = headerValue("BAYERPAT");
	if (bayer && _inDim.nc == 1 && _inDim.nx > 1 && _inDim.ny > 1) {
		_bayer = bayerPatternInFileOrder(*bayer, _isTopDown, _inDim.ny,
		                                 headerInt("XBAYROFF"), headerInt("YBAYROFF"));
	}

	if (_bayer.empty()) {
		_outDim = { _inDim.nx, _inDim.ny, _inDim.nc, 8 };
	}
	else {
		// One colour pixel for each 2x2 block of the mosaic
		_outDim = { _inDim.nx / 2, _inDim.ny / 2, 3, 8 };
	}
}


template <typename T>
bool FitsImage::readPixels(int fitsType, std::vector<long>& firstPixel, T* dst) {
	const LONGLONG npixels = static_cast<LONGLONG>(_inDim.nx) * _inDim.ny * _inDim.nc;
	int anynul = 0;
	int status = 0;
	if (fits_read_pix(_fptr, fitsType, firstPixel.data(), npixels, NULL, dst, &anynul, &status)) {
		writeToLogFile("fits_read_pix failed with status " + std::to_string(status));
		return false;
	}
	return true;
}


template <typename T>
void FitsImage::renderSamples(std::valarray<T>& samples, int depth, unsigned char* pixData) {
	if (!_bayer.empty()) {
		std::valarray<T> debayered(static_cast<size_t>(_outDim.nx) * _outDim.ny * 3);
		super_pixel(samples, debayered, _inDim.nx, _inDim.ny, _bayer);
		samples = std::move(debayered);
	}
	StretchParams params;
	computeParamsAllChannels(samples, params, depth, _outDim);
	stretchToInterleaved8(samples, params, _outDim, !_isTopDown, pixData);
}


bool FitsImage::render(unsigned char* pixData) {
	if (_outDim.nx < 1 || _outDim.ny < 1) {
		return false;
	}
	const size_t npixels = static_cast<size_t>(_inDim.nx) * _inDim.ny * _inDim.nc;
	std::vector<long> firstPixel(_naxis, 1);

	if (_readsAsUnsignedShort) {
		std::valarray<unsigned short> samples(npixels);
		if (!readPixels(TUSHORT, firstPixel, &samples[0])) {
			return false;
		}
		renderSamples(samples, _inDim.depth, pixData);
		return true;
	}

	if (_readsAsSignedShort) {
		std::valarray<short> raw(npixels);
		if (!readPixels(TSHORT, firstPixel, &raw[0])) {
			return false;
		}
		if (raw.min() >= 0) {
			// Unsigned short holds every value exactly.
			std::valarray<unsigned short> samples(npixels);
			std::copy(std::begin(raw), std::end(raw), std::begin(samples));
			renderSamples(samples, _inDim.depth, pixData);
		}
		else {
			// Negative pixels are the darkest in the image, but casting them to
			// unsigned would wrap them to the brightest values. Float keeps
			// them, and the stretch clamps them to black. FLOAT_IMG makes the
			// stretch measure the input range instead of assuming 65536.
			std::valarray<float> samples(npixels);
			std::copy(std::begin(raw), std::end(raw), std::begin(samples));
			renderSamples(samples, FLOAT_IMG, pixData);
		}
		return true;
	}

	std::valarray<float> samples(npixels);
	if (!readPixels(TFLOAT, firstPixel, &samples[0])) {
		return false;
	}
	// Scaled integer data can go past the range of its stored integers.
	// FLOAT_IMG makes the stretch measure the input range, as it does for float
	// data, rather than assume 0..255 or 0..65535. BITPIX=16 data only gets
	// here when it is scaled.
	renderSamples(samples, _isScaled ? FLOAT_IMG : _inDim.depth, pixData);
	return true;
}


// Windows raises EXCEPTION_IN_PAGE_ERROR when it cannot read a page of a mapped
// file. cfitsio divides by zero when the header of a compressed image is
// damaged, for example when an axis or a tile has no length. While a
// FileErrorsAsExceptions exists, both become C++ exceptions, so that the file
// is closed as usual. Other errors are left alone, so that real bugs are not
// hidden. This file is compiled with /EHa, which the translation needs.
class FileErrorsAsExceptions {
public:
	FileErrorsAsExceptions() : _previous(_set_se_translator(translate)) {}
	~FileErrorsAsExceptions() { _set_se_translator(_previous); }
	FileErrorsAsExceptions(const FileErrorsAsExceptions&) = delete;
	FileErrorsAsExceptions& operator=(const FileErrorsAsExceptions&) = delete;

private:
	static void translate(unsigned int code, EXCEPTION_POINTERS*) {
		if (code == EXCEPTION_IN_PAGE_ERROR) {
			throw std::runtime_error("the file can no longer be read");
		}
		if (code == EXCEPTION_INT_DIVIDE_BY_ZERO) {
			throw std::runtime_error("the header is damaged");
		}
	}

	_se_translator_function _previous;
};


static FitsImage* createImage(const wchar_t* path) {
	const FileErrorsAsExceptions translation;
	try {
		return new FitsImage(path);
	}
	catch (const std::exception& e) {
		writeToLogFile(e.what());
		return nullptr;
	}
}


static int renderImage(FitsImage* fits, unsigned char* data) {
	const FileErrorsAsExceptions translation;
	try {
		return fits->render(data) ? 1 : 0;
	}
	catch (const std::exception& e) {
		writeToLogFile(e.what());
		return 0;
	}
}


static string joinHeader(const FitsImage* fits) {
	string text;
	for (const HeaderEntry& entry : fits->header()) {
		text += entry.key + '\x1f' + entry.value + '\x1f' + entry.comment + '\x1e';
	}
	return text;
}


FitsImage* FitsImageCreate(const wchar_t* path) {
	return path ? createImage(path) : nullptr;
}


ImageDim FitsImageGetOutputDim(const FitsImage* fits) {
	return fits ? fits->outputDim() : ImageDim{};
}


int FitsImageGetPixData(FitsImage* fits, unsigned char* data) {
	return fits && data ? renderImage(fits, data) : 0;
}


int FitsImageGetHeader(const FitsImage* fits, char* buffer, int bufferSize) {
	if (!fits) {
		return 0;
	}
	try {
		const string text = joinHeader(fits);
		if (buffer && bufferSize >= 0 && text.size() <= static_cast<size_t>(bufferSize)) {
			memcpy(buffer, text.data(), text.size());
		}
		return static_cast<int>(text.size());
	}
	catch (const std::exception&) {
		return 0;
	}
}


void FitsImageDestroy(FitsImage* fits) {
	delete fits;
}
