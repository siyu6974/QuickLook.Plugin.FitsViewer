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

// Tests of viewer_core.dll through the functions the plugin calls. The test
// files are written with cfitsio into a temporary folder. Run it without
// arguments; the exit code is the number of failed checks.

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "fitsio.h"
#include "FitsImage.h"

using std::string;
using std::vector;
using std::wstring;

static int failures = 0;
static const char* currentTest = "";

#define CHECK(condition) \
	do { if (!(condition)) { failures++; printf("FAIL %s, line %d: %s\n", currentTest, __LINE__, #condition); } } while (0)

static wstring tempFolder;


// Writes a FITS file with cfitsio and moves it to the given name, which may
// hold any characters.
static wstring writeFile(const wstring& name, const std::function<void(fitsfile*, int*)>& fill) {
	const wstring scratch = tempFolder + L"scratch.fits";
	DeleteFileW(scratch.c_str());
	char narrow[MAX_PATH];
	WideCharToMultiByte(CP_ACP, 0, scratch.c_str(), -1, narrow, MAX_PATH, NULL, NULL);
	fitsfile* f = nullptr;
	int status = 0;
	fits_create_diskfile(&f, narrow, &status);
	fill(f, &status);
	fits_close_file(f, &status);
	if (status) {
		failures++;
		printf("FAIL %s: the test file was not written, status %d\n", currentTest, status);
	}
	const wstring path = tempFolder + name;
	MoveFileExW(scratch.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
	return path;
}


struct Rendered {
	bool opened = false;
	bool rendered = false;
	ImageDim dim{};
	vector<unsigned char> pixels;
	vector<string> keys;                // in file order
	std::map<string, string> values;    // the first card of each name
	std::map<string, string> comments;

	int at(int x, int y, int c = 0) const { return pixels[((size_t)y * dim.nx + x) * dim.nc + c]; }
};


static Rendered open(const wstring& path) {
	Rendered r;
	FitsImage* fits = FitsImageCreate(path.c_str());
	if (!fits) {
		return r;
	}
	r.opened = true;
	r.dim = FitsImageGetOutputDim(fits);
	r.pixels.resize(std::max<size_t>(1, (size_t)r.dim.nx * r.dim.ny * r.dim.nc));
	r.rendered = FitsImageGetPixData(fits, r.pixels.data()) == 1;

	string text(FitsImageGetHeader(fits, nullptr, 0), '\0');
	FitsImageGetHeader(fits, &text[0], (int)text.size());
	for (size_t start = 0; start < text.size(); ) {
		const size_t end = text.find('\x1e', start);
		const size_t a = text.find('\x1f', start);
		const size_t b = text.find('\x1f', a + 1);
		const string key = text.substr(start, a - start);
		r.keys.push_back(key);
		r.values.emplace(key, text.substr(a + 1, b - a - 1));
		r.comments.emplace(key, text.substr(b + 1, end - b - 1));
		start = end + 1;
	}
	FitsImageDestroy(fits);
	return r;
}


static void writeImage(fitsfile* f, int* status, int bitpix, int nx, int ny, int nc, int type, void* data) {
	long naxes[3] = { nx, ny, nc };
	fits_create_img(f, bitpix, nc > 1 ? 3 : 2, naxes, status);
	fits_write_img(f, type, 1, (LONGLONG)nx * ny * nc, data, status);
}


// A brightness that rises from left to right and from top to bottom, on top of
// a flat sky, so that flips and swaps show.
static vector<float> ramp(int nx, int ny) {
	vector<float> v((size_t)nx * ny);
	for (int y = 0; y < ny; y++) {
		for (int x = 0; x < nx; x++) {
			v[(size_t)y * nx + x] = (float)(1000 + x * 10 + y * 40);
		}
	}
	return v;
}


// A mosaic of a dark scene with a red, a green, a blue and a white patch, one in
// the middle of each quadrant, as a sensor with the pattern `pattern` at the top
// left sees it. Row 0 is the top. Most of the scene is dark, as a sky is, so the
// stretch takes the dark part for the background.
static vector<unsigned short> mosaic(const string& pattern, int nx, int ny) {
	vector<unsigned short> v((size_t)nx * ny);
	for (int y = 0; y < ny; y++) {
		for (int x = 0; x < nx; x++) {
			const char filter = pattern[(y % 2) * 2 + x % 2];
			const bool left = x < nx / 2, top = y < ny / 2;
			const char colour = top ? (left ? 'R' : 'G') : (left ? 'B' : 'W');
			const bool inPatch = std::abs(x % (nx / 2) - nx / 4) < nx / 8 && std::abs(y % (ny / 2) - ny / 4) < ny / 8;
			const bool isLit = inPatch && (colour == filter || colour == 'W');
			const int noise = (x * 7 + y * 13) % 50;
			v[(size_t)y * nx + x] = (unsigned short)((isLit ? 20000 : 1000) + noise);
		}
	}
	return v;
}


static bool isColour(const Rendered& r, int x, int y, char colour) {
	const int c[3] = { r.at(x, y, 0), r.at(x, y, 1), r.at(x, y, 2) };
	for (int i = 0; i < 3; i++) {
		const bool expected = colour == 'W' || colour == "RGB"[i];
		const int other = colour == 'W' ? 0 : c[colour == 'R' ? 0 : colour == 'G' ? 1 : 2];
		if (expected ? c[i] < 128 : c[i] >= other) {
			return false;
		}
	}
	return true;
}


static bool showsScene(const Rendered& r) {
	if (!r.rendered || r.dim.nc != 3) {
		return false;
	}
	const int l = r.dim.nx / 4, rgt = r.dim.nx * 3 / 4, t = r.dim.ny / 4, b = r.dim.ny * 3 / 4;
	return isColour(r, l, t, 'R') && isColour(r, rgt, t, 'G') && isColour(r, l, b, 'B') && isColour(r, rgt, b, 'W');
}


// BAYERPAT names the pattern at the top left of the shown image, whatever order
// the rows are stored in and whether their number is even or odd.
static void testBayerPatternsAndRowOrder() {
	for (const char* pattern : { "RGGB", "BGGR", "GRBG", "GBRG" }) {
		for (const char* order : { "TOP-DOWN", "BOTTOM-UP", "" }) {
			for (int ny : { 40, 41 }) {
				for (int nx : { 60, 61 }) {
					const vector<unsigned short> scene = mosaic(pattern, nx, ny);
					vector<unsigned short> stored = scene;
					if (string(order) == "BOTTOM-UP") {
						for (int y = 0; y < ny; y++) {
							std::copy_n(&scene[(size_t)(ny - 1 - y) * nx], nx, &stored[(size_t)y * nx]);
						}
					}
					const Rendered r = open(writeFile(L"bayer.fits", [&](fitsfile* f, int* s) {
						writeImage(f, s, USHORT_IMG, nx, ny, 1, TUSHORT, stored.data());
						fits_write_key_str(f, "BAYERPAT", pattern, NULL, s);
						if (*order) fits_write_key_str(f, "ROWORDER", order, NULL, s);
					}));
					CHECK(r.dim.nx == nx / 2 && r.dim.ny == ny / 2);
					if (!showsScene(r)) {
						failures++;
						printf("FAIL %s: wrong colours for %s %s %d x %d\n", currentTest, pattern, order, nx, ny);
					}
				}
			}
		}
	}
}


// XBAYROFF and YBAYROFF move the pattern: the first pixel of a file with
// XBAYROFF = 1 has the filter of the second column of BAYERPAT.
static void testBayerOffsets() {
	for (const char* order : { "TOP-DOWN", "BOTTOM-UP" }) {
		for (int ny : { 40, 41 }) {
			for (int dx : { 0, 1 }) {
				for (int dy : { 0, 1 }) {
					const string base = "RGGB";
					string shifted = base;
					for (int i = 0; i < 4; i++) {
						shifted[i] = base[((i / 2 + dy) % 2) * 2 + (i % 2 + dx) % 2];
					}
					const vector<unsigned short> scene = mosaic(shifted, 60, ny);
					vector<unsigned short> stored = scene;
					if (string(order) == "BOTTOM-UP") {
						for (int y = 0; y < ny; y++) {
							std::copy_n(&scene[(size_t)(ny - 1 - y) * 60], 60, &stored[(size_t)y * 60]);
						}
					}
					const Rendered r = open(writeFile(L"offset.fits", [&](fitsfile* f, int* s) {
						writeImage(f, s, USHORT_IMG, 60, ny, 1, TUSHORT, stored.data());
						fits_write_key_str(f, "BAYERPAT", base.c_str(), NULL, s);
						fits_write_key_str(f, "ROWORDER", order, NULL, s);
						fits_write_key_lng(f, "XBAYROFF", dx, NULL, s);
						fits_write_key_lng(f, "YBAYROFF", dy, NULL, s);
					}));
					CHECK(showsScene(r));
				}
			}
		}
	}
}


static void testMonoRowOrder() {
	vector<float> v = ramp(50, 30);
	for (const char* order : { "TOP-DOWN", "BOTTOM-UP" }) {
		const Rendered r = open(writeFile(L"mono.fits", [&](fitsfile* f, int* s) {
			writeImage(f, s, USHORT_IMG, 50, 30, 1, TFLOAT, v.data());
			fits_write_key_str(f, "ROWORDER", order, NULL, s);
		}));
		CHECK(r.rendered && r.dim.nx == 50 && r.dim.ny == 30 && r.dim.nc == 1);
		CHECK(r.at(49, 0) > r.at(0, 0));
		CHECK((r.at(0, 29) > r.at(0, 0)) == (string(order) == "TOP-DOWN"));
	}
}


// The same picture has to look the same in every sample format.
static void testSampleFormats() {
	vector<float> v = ramp(50, 30);
	vector<float> unit(v);
	for (float& x : unit) x /= 65535;
	struct { const char* name; int bitpix; vector<float>* data; } formats[] = {
		{ "i16", SHORT_IMG, &v }, { "u16", USHORT_IMG, &v }, { "i32", LONG_IMG, &v },
		{ "u32", ULONG_IMG, &v }, { "f32", FLOAT_IMG, &v }, { "f64", DOUBLE_IMG, &v }, { "f32 0..1", FLOAT_IMG, &unit },
	};
	const Rendered reference = open(writeFile(L"reference.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, USHORT_IMG, 50, 30, 1, TFLOAT, v.data());
	}));
	CHECK(reference.rendered);
	for (const auto& format : formats) {
		const Rendered r = open(writeFile(L"format.fits", [&](fitsfile* f, int* s) {
			writeImage(f, s, format.bitpix, 50, 30, 1, TFLOAT, format.data->data());
		}));
		int largest = 0;
		for (size_t i = 0; r.rendered && i < reference.pixels.size(); i++) {
			largest = std::max(largest, std::abs(r.pixels[i] - reference.pixels[i]));
		}
		if (!r.rendered || largest > 2) {
			failures++;
			printf("FAIL %s: %s differs by %d\n", currentTest, format.name, largest);
		}
	}

	// 8-bit data has its own range, so it cannot hold the same picture.
	for (float& x : v) x = std::floor(x / 20);
	const Rendered bytes = open(writeFile(L"u8.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, BYTE_IMG, 50, 30, 1, TFLOAT, v.data());
	}));
	CHECK(bytes.rendered && bytes.at(0, 0) < bytes.at(25, 15) && bytes.at(25, 15) < bytes.at(49, 29));
}


// Unsigned 32-bit data above 65535 used to clip to white.
static void testBright32BitData() {
	vector<double> v;
	for (float x : ramp(50, 30)) v.push_back(x * 1000000.0);
	const Rendered r = open(writeFile(L"bright.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, ULONG_IMG, 50, 30, 1, TDOUBLE, v.data());
	}));
	CHECK(r.rendered);
	CHECK(r.at(0, 0) < r.at(25, 15) && r.at(25, 15) < r.at(49, 29));
}


static void testNegativeSigned16() {
	vector<float> v = ramp(50, 30);
	v[0] = -500;
	const Rendered r = open(writeFile(L"negative.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, SHORT_IMG, 50, 30, 1, TFLOAT, v.data());
	}));
	CHECK(r.rendered);
	CHECK(r.at(0, 0) == 0);
	CHECK(r.at(49, 29) > r.at(1, 0));
}


static void testBlankPixels() {
	vector<float> v = ramp(50, 30);
	const Rendered clean = open(writeFile(L"clean.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, FLOAT_IMG, 50, 30, 1, TFLOAT, v.data());
	}));
	for (int i = 0; i < 100; i++) v[i] = std::numeric_limits<float>::quiet_NaN();
	v[100] = std::numeric_limits<float>::infinity();
	const Rendered r = open(writeFile(L"nan.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, FLOAT_IMG, 50, 30, 1, TFLOAT, v.data());
	}));
	CHECK(r.rendered);
	CHECK(r.at(0, 0) == 0);
	CHECK(r.at(0, 2) == 255);
	CHECK(std::abs(r.at(25, 15) - clean.at(25, 15)) < 25);

	std::fill(v.begin(), v.end(), std::numeric_limits<float>::quiet_NaN());
	CHECK(open(writeFile(L"allnan.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, FLOAT_IMG, 50, 30, 1, TFLOAT, v.data());
	})).rendered);
}


static void testColourPlanes() {
	vector<float> v;
	for (int c = 0; c < 3; c++) {
		for (float x : ramp(50, 30)) v.push_back(x + (c == 2 ? 70000.f : 0.f));
	}
	const Rendered r = open(writeFile(L"rgb.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, FLOAT_IMG, 50, 30, 3, TFLOAT, v.data());
	}));
	CHECK(r.rendered && r.dim.nc == 3);
	// A range from the first plane alone would clip the brighter blue plane.
	CHECK(r.at(0, 0, 2) < r.at(49, 29, 2));

	// A cube with a single plane is a mono image.
	const Rendered single = open(writeFile(L"single.fits", [&](fitsfile* f, int* s) {
		long naxes[3] = { 50, 30, 1 };
		fits_create_img(f, FLOAT_IMG, 3, naxes, s);
		fits_write_img(f, TFLOAT, 1, 1500, v.data(), s);
	}));
	CHECK(single.rendered && single.dim.nc == 1);
}


static void testImageInExtension() {
	vector<float> v = ramp(50, 30);
	const Rendered r = open(writeFile(L"extension.fits", [&](fitsfile* f, int* s) {
		fits_create_img(f, BYTE_IMG, 0, NULL, s);
		fits_write_key_str(f, "OBJECT", "M 31", NULL, s);
		fits_write_key_str(f, "FILTER", "from primary", NULL, s);
		const char* type[] = { "COL" };
		const char* form[] = { "1J" };
		fits_create_tbl(f, BINARY_TBL, 0, 1, const_cast<char**>(type), const_cast<char**>(form), NULL, "TABLE", s);
		writeImage(f, s, USHORT_IMG, 50, 30, 1, TFLOAT, v.data());
		fits_write_key_str(f, "FILTER", "Ha", NULL, s);
	}));
	CHECK(r.rendered && r.dim.nx == 50 && r.dim.ny == 30);
	CHECK(r.values.at("NAXIS") == "2");
	CHECK(r.values.at("FILTER") == "Ha");
	CHECK(r.values.at("OBJECT") == "M 31");
}


static void testCompressedImages() {
	vector<unsigned short> scene = mosaic("RGGB", 200, 120);
	vector<int> types = { RICE_1, GZIP_1, GZIP_2, HCOMPRESS_1 };
#ifdef _WIN64
	// The 32-bit cfitsio corrupts its memory when it writes PLIO. Reading, all
	// the plugin does, works in both.
	types.push_back(PLIO_1);
#endif
	for (int type : types) {
		const Rendered r = open(writeFile(L"compressed.fits.fz", [&](fitsfile* f, int* s) {
			fits_set_compression_type(f, type, s);
			if (type == HCOMPRESS_1) {
				long tile[2] = { 200, 20 };
				fits_set_tile_dim(f, 2, tile, s);
			}
			// cfitsio writes PLIO only for data without an offset. The scene's
			// values are the same as signed and as unsigned numbers.
			const bool isPlio = type == PLIO_1;
			writeImage(f, s, isPlio ? SHORT_IMG : USHORT_IMG, 200, 120, 1, isPlio ? TSHORT : TUSHORT, scene.data());
			fits_write_key_str(f, "BAYERPAT", "RGGB", NULL, s);
		}));
		if (!showsScene(r)) {
			failures++;
			printf("FAIL %s: compression type %d\n", currentTest, type);
		}
		// The header of the image, not of the table it is stored in
		CHECK(r.values.count("NAXIS1") && r.values.at("NAXIS1") == "200");
		CHECK(!r.values.count("TTYPE1"));
	}
}


static void testHeaderText() {
	vector<float> v = ramp(10, 10);
	const wstring path = writeFile(L"header.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, USHORT_IMG, 10, 10, 1, TFLOAT, v.data());
		fits_write_key_str(f, "DATE-OBS", "2024-01-12T02:55:15.123", "start; of: exposure", s);
		fits_write_key_str(f, "OBSERVER", "O'Brien; a: b", NULL, s);
		fits_write_record(f, "EXPTIME =                300.0 / [s] exposure", s);
		fits_write_record(f, "FLAG    =                    T", s);
		fits_write_key_str(f, "SITE", "caf#", NULL, s);
		fits_write_key_longwarn(f, s);
		fits_write_key_longstr(f, "LONGKEY", string(150, 'x').c_str(), "the end", s);
		fits_write_history(f, "one", s);
		fits_write_history(f, "two", s);
		fits_write_key_str(f, "AAA", "last", NULL, s);
	});
	// cfitsio writes only ASCII, so put a Latin-1 letter in place of the '#'.
	FILE* file = nullptr;
	_wfopen_s(&file, path.c_str(), L"r+b");
	for (int c, position = 0; (c = fgetc(file)) != EOF; position++) {
		if (c == '#') {
			fseek(file, position, SEEK_SET);
			fputc(0xe9, file);
			break;
		}
	}
	fclose(file);
	const Rendered r = open(path);
	CHECK(r.values.at("DATE-OBS") == "2024-01-12T02:55:15.123");
	CHECK(r.comments.at("DATE-OBS") == "start; of: exposure");
	CHECK(r.values.at("OBSERVER") == "O'Brien; a: b");
	CHECK(r.values.at("EXPTIME") == "300.0");
	CHECK(r.values.at("FLAG") == "T");
	CHECK(r.values.at("SITE") == "caf\xc3\xa9");
	CHECK(r.values.at("LONGKEY") == string(150, 'x'));
	CHECK(std::count(r.keys.begin(), r.keys.end(), "HISTORY") == 2);
	CHECK(r.keys.front() == "SIMPLE" && r.keys.back() == "AAA");
}


static void testFileNames() {
	vector<float> v = ramp(10, 10);
	for (const wchar_t* name : { L"brackets [1][2,3] (x).fits", L"\x661f\x7a7a caf\xe9 \x043d\x0435\x0431\x043e.fits", L"emoji \xd83c\xdf0c.fits" }) {
		const wstring path = writeFile(name, [&](fitsfile* f, int* s) {
			writeImage(f, s, USHORT_IMG, 10, 10, 1, TFLOAT, v.data());
		});
		CHECK(open(path).rendered);
		CHECK(DeleteFileW(path.c_str()));   // nothing holds the file any more
	}
}


// Files that are not images must be refused, not crash the program.
static void testFilesWithoutImage() {
	Rendered r = open(writeFile(L"noimage.fits", [&](fitsfile* f, int* s) {
		fits_create_img(f, BYTE_IMG, 0, NULL, s);
		fits_write_key_str(f, "OBJECT", "a table", NULL, s);
		const char* type[] = { "COL" };
		const char* form[] = { "1J" };
		fits_create_tbl(f, BINARY_TBL, 0, 1, const_cast<char**>(type), const_cast<char**>(form), NULL, "TABLE", s);
	}));
	CHECK(r.opened && !r.rendered && r.dim.nx == 0);
	CHECK(r.values.at("OBJECT") == "a table");

	r = open(writeFile(L"spectrum.fits", [&](fitsfile* f, int* s) {
		long naxes[1] = { 100 };
		vector<float> v(100, 1.f);
		fits_create_img(f, FLOAT_IMG, 1, naxes, s);
		fits_write_img(f, TFLOAT, 1, 100, v.data(), s);
	}));
	CHECK(r.opened && !r.rendered && r.dim.nx == 0);

	CHECK(!open(tempFolder + L"missing.fits").opened);
	CHECK(!open(tempFolder).opened);

	for (int kind = 0; kind < 2; kind++) {
		const wstring path = tempFolder + L"junk.fits";
		FILE* file = nullptr;
		_wfopen_s(&file, path.c_str(), L"wb");
		for (int i = 0; kind == 1 && i < 10000; i++) fputc((i * 31) & 0xff, file);
		fclose(file);
		CHECK(!open(path).rendered);
	}
}


static void testTruncatedFile() {
	vector<float> v = ramp(500, 300);
	const wstring path = writeFile(L"truncated.fits", [&](fitsfile* f, int* s) {
		writeImage(f, s, USHORT_IMG, 500, 300, 1, TFLOAT, v.data());
	});
	// The image ends at byte 302880. A file that only lacks the padding after it
	// is complete.
	for (long long size : { 302880LL, 299520LL, 100000LL, 5760LL, 3000LL, 2880LL, 1000LL }) {
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
		LARGE_INTEGER position;
		position.QuadPart = size;
		SetFilePointerEx(file, position, NULL, FILE_BEGIN);
		SetEndOfFile(file);
		CloseHandle(file);
		const Rendered r = open(path);
		CHECK(r.rendered == (size == 302880));
		CHECK(r.opened || size < 2880);
	}

	// The same for a compressed image
	vector<unsigned short> scene = mosaic("RGGB", 200, 120);
	const wstring compressed = writeFile(L"truncated.fz", [&](fitsfile* f, int* s) {
		fits_set_compression_type(f, RICE_1, s);
		writeImage(f, s, USHORT_IMG, 200, 120, 1, TUSHORT, scene.data());
	});
	HANDLE file = CreateFileW(compressed.c_str(), GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	SetFilePointer(file, -6000, NULL, FILE_END);
	SetEndOfFile(file);
	CloseHandle(file);
	const Rendered r = open(compressed);
	CHECK(r.opened && !r.rendered);
}


// Damaged headers that make cfitsio divide by zero: one when the image is read,
// the other already when the file is opened.
static void testDamagedCompressedHeader() {
	const struct { const char* card; const char* value; } damages[] = {
		{ "ZNAXIS  =", " 3" },   // a third axis, whose length is missing
		{ "ZVAL1   =", " 0" },   // blocks of no pixels
	};
	vector<unsigned short> scene = mosaic("RGGB", 200, 120);
	for (const auto& damage : damages) {
		const wstring path = writeFile(L"damaged.fz", [&](fitsfile* f, int* s) {
			fits_set_compression_type(f, RICE_1, s);
			writeImage(f, s, USHORT_IMG, 200, 120, 1, TUSHORT, scene.data());
		});
		FILE* file = nullptr;
		_wfopen_s(&file, path.c_str(), L"r+b");
		char card[81] = { 0 };
		bool isDamaged = false;
		while (!isDamaged && fread(card, 1, 80, file) == 80) {
			if (strncmp(card, damage.card, 9) == 0) {
				fseek(file, -52, SEEK_CUR);   // the last two digits of the value
				fputs(damage.value, file);
				isDamaged = true;
			}
		}
		fclose(file);
		CHECK(isDamaged);
		CHECK(!open(path).rendered);
		CHECK(DeleteFileW(path.c_str()));   // nothing holds the file any more
	}
}


int wmain(int argc, wchar_t** argv) {
	setvbuf(stdout, nullptr, _IONBF, 0);   // keep what was printed if a test crashes
	// With a file name, times one file: for trying real frames by hand.
	for (int i = 1; i < argc; i++) {
		const ULONGLONG start = GetTickCount64();
		const Rendered r = open(argv[i]);
		printf("%ls: opened %d, rendered %d, %d x %d x %d, %zu cards, %llu ms\n", argv[i], r.opened, r.rendered,
		       r.dim.nx, r.dim.ny, r.dim.nc, r.keys.size(), GetTickCount64() - start);
	}
	if (argc > 1) {
		return 0;
	}

	wchar_t temp[MAX_PATH];
	GetTempPathW(MAX_PATH, temp);
	tempFolder = wstring(temp) + L"viewer_core_tests_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
	CreateDirectoryW(tempFolder.c_str(), NULL);

	const struct { const char* name; void (*run)(); } tests[] = {
		{ "Bayer patterns and row order", testBayerPatternsAndRowOrder },
		{ "Bayer offsets", testBayerOffsets },
		{ "Mono row order", testMonoRowOrder },
		{ "Sample formats", testSampleFormats },
		{ "Bright 32-bit data", testBright32BitData },
		{ "Negative signed 16-bit data", testNegativeSigned16 },
		{ "Blank pixels", testBlankPixels },
		{ "Colour planes", testColourPlanes },
		{ "Image in an extension", testImageInExtension },
		{ "Compressed images", testCompressedImages },
		{ "Header text", testHeaderText },
		{ "File names", testFileNames },
		{ "Files without an image", testFilesWithoutImage },
		{ "Truncated file", testTruncatedFile },
		{ "Damaged compressed header", testDamagedCompressedHeader },
	};
	for (const auto& test : tests) {
		currentTest = test.name;
		const int before = failures;
		try {
			test.run();
		}
		catch (const std::exception& e) {
			failures++;
			printf("FAIL %s: %s\n", test.name, e.what());
		}
		printf("%s  %s\n", failures == before ? "ok  " : "FAIL", test.name);
	}

	WIN32_FIND_DATAW found;
	HANDLE search = FindFirstFileW((tempFolder + L"*").c_str(), &found);
	do {
		DeleteFileW((tempFolder + found.cFileName).c_str());
	} while (FindNextFileW(search, &found));
	FindClose(search);
	RemoveDirectoryW(tempFolder.c_str());

	printf(failures ? "%d checks failed\n" : "All tests passed\n", failures);
	return failures;
}
