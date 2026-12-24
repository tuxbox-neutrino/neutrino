/*
 * test_picsize.cpp - the size of a picture and the buffer it is decoded into
 *
 * Copyright (C) 2026 Tuxbox-Project
 *
 * License: GPL-2.0-or-later
 *
 * The pictures are written into a folder of their own under /tmp and read with
 * the loaders the program runs. decode() does that in the way the picture viewer
 * does: the size first, then the picture into a buffer made for that size, with
 * guard bytes behind it no loader may touch. WebP is left out, as not every build
 * has it.
 */

#include "support/catch.hpp"

#include <config.h>
#include <driver/pictureviewer/nanosvg.h>
#include <driver/pictureviewer/picsize.h>
#include <driver/pictureviewer/pictureviewer.h>

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#undef HAVE_STDLIB_H // jpeglib.h defines it again
extern "C" {
#include <jpeglib.h>
}
#include <driver/pictureviewer/picjpeg.h>
#include <png.h>

extern int fh_png_getsize(const char *, int *, int *, int, int);
extern int fh_png_load(const char *, unsigned char **, int *, int *);
extern int png_load_ext(const char *, unsigned char **, int *, int *, int *);
extern int fh_gif_getsize(const char *, int *, int *, int, int);
extern int fh_gif_load(const char *, unsigned char **, int *, int *);
extern int fh_jpeg_getsize(const char *, int *, int *, int, int);
extern int fh_jpeg_load(const char *, unsigned char **, int *, int *);
extern int fh_bmp_getsize(const char *, int *, int *, int, int);
extern int fh_bmp_load(const char *, unsigned char **, int *, int *);
extern int fh_crw_getsize(const char *, int *, int *, int, int);
extern int fh_crw_load(const char *, unsigned char **, int *, int *);
extern int fh_svg_getsize(const char *, int *, int *, int, int);
extern int fh_svg_load(const char *, unsigned char **, int *, int *);
extern int svg_load_ext(const char *, unsigned char **, int *, int *, int *);

namespace
{

typedef std::vector<unsigned char> Bytes;
typedef int (*GetSize)(const char *, int *, int *, int, int);
typedef int (*Load)(const char *, unsigned char **, int *, int *);

// for the loaders that give four bytes a pixel where the picture has alpha
int loadPngExt(const char *name, unsigned char **buffer, int *x, int *y)
{
	int bpp = 0;
	const int ret = png_load_ext(name, buffer, x, y, &bpp);
	CHECK((ret != FH_ERROR_OK || bpp == 4));
	return ret;
}

// The same of a PNG in which nothing is transparent.
int loadPngExtRgb(const char *name, unsigned char **buffer, int *x, int *y)
{
	int bpp = 0;
	const int ret = png_load_ext(name, buffer, x, y, &bpp);
	CHECK(bpp == 3);
	return ret;
}

int loadSvgExt(const char *name, unsigned char **buffer, int *x, int *y)
{
	int bpp = 0;
	const int ret = svg_load_ext(name, buffer, x, y, &bpp);
	CHECK(bpp == 4);
	return ret;
}

// What came of reading a picture.
struct Picture
{
	int size, load;		// what the two readings answered
	int w, h;
	bool kept;		// nothing was written behind the buffer
	Bytes pixels;
	int per;

	std::string at(int x, int y) const
	{
		char hex[16] = "";
		const size_t i = ((size_t) y * w + x) * per;
		if (load == FH_ERROR_OK && x < w && y < h && i + per <= pixels.size())
			for (int k = 0; k < per; ++k)
				snprintf(hex + 2 * k, 3, "%02x", pixels[i + k]);
		return hex;
	}
};

// Reads the size of one file and decodes the other: the same one twice, or one
// that took its place in between.
Picture decode(GetSize getSize, Load load, const std::string &name, const std::string &then = "",
	       int per = 3, int wanted = INT_MAX)
{
	const size_t kGuard = 256 * 1024;
	Picture p;
	p.load = -1;
	p.w = p.h = 0;
	p.kept = true;
	p.per = per;
	p.size = getSize(name.c_str(), &p.w, &p.h, wanted, wanted);
	if (p.size != FH_ERROR_OK)
		return p;
	REQUIRE(picSizeOk(p.w, p.h));

	const size_t bytes = (size_t) p.w * p.h * per;
	unsigned char *const made = (unsigned char *) malloc(bytes + kGuard);
	REQUIRE(made != NULL);
	memset(made, 0xa5, bytes + kGuard);
	unsigned char *buffer = made;
	p.load = load((then.empty() ? name : then).c_str(), &buffer, &p.w, &p.h);
	if (buffer == made)
	{
		for (size_t i = bytes; i < bytes + kGuard; ++i)
			p.kept = p.kept && made[i] == 0xa5;
		// the size it gives has to be one the buffer holds
		p.kept = p.kept && (p.load != FH_ERROR_OK || (size_t) p.w * p.h * per <= bytes);
	}
	if (p.load == FH_ERROR_OK && p.kept)
		p.pixels.assign(buffer, buffer + (size_t) p.w * p.h * per);
	free(buffer);
	return p;
}

void le(Bytes &out, unsigned value, int bytes)
{
	for (; bytes > 0; --bytes, value >>= 8)
		out.push_back(value & 0xff);
}

void append(Bytes &out, const Bytes &more)
{
	out.insert(out.end(), more.begin(), more.end());
}

// A folder of its own for a case, with the pictures it writes; gone with it.
class Dir
{
	std::string path;
	std::vector<std::string> files;

public:
	Dir()
	{
		char dir[] = "/tmp/test_picsize_XXXXXX";
		REQUIRE(mkdtemp(dir) != NULL);
		path = dir;
	}
	~Dir()
	{
		for (size_t i = 0; i < files.size(); ++i)
			unlink(files[i].c_str());
		rmdir(path.c_str());
	}

	std::string name(const std::string &file)
	{
		files.push_back(path + "/" + file);
		return files.back();
	}

	std::string write(const std::string &file, const void *data, size_t size)
	{
		const std::string f = name(file);
		FILE *fh = fopen(f.c_str(), "wb");
		REQUIRE(fh != NULL);
		REQUIRE(fwrite(data, 1, size, fh) == size);
		REQUIRE(fclose(fh) == 0);
		return f;
	}

	std::string write(const std::string &file, const Bytes &data)
	{
		return write(file, data.data(), data.size());
	}

	// one color, half of it seen through where it has alpha
	std::string png(const std::string &file, int w, int h, bool alpha = false)
	{
		const int per = alpha ? 4 : 3;
		Bytes line((size_t) w * per, 0x80);
		for (size_t i = 0; i < line.size(); i += per)
			line[i] = 0xff;
		return png(file, w, h, 8, alpha ? PNG_COLOR_TYPE_RGB_ALPHA : PNG_COLOR_TYPE_RGB, line);
	}

	/* A PNG of that depth and color type, all of its lines the same. more puts in
	   what goes before them. */
	std::string png(const std::string &file, int w, int h, int depth, int type, const Bytes &line,
			void (*more)(png_structp, png_infop) = NULL, bool interlaced = false)
	{
		const std::string f = name(file);
		FILE *fh = fopen(f.c_str(), "wb");
		REQUIRE(fh != NULL);
		png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
		REQUIRE(png != NULL);
		png_infop info = png_create_info_struct(png);
		REQUIRE(info != NULL);
		png_init_io(png, fh);
		png_set_IHDR(png, info, w, h, depth, type, interlaced ? PNG_INTERLACE_ADAM7 : PNG_INTERLACE_NONE,
			     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
		if (more)
			more(png, info);
		png_write_info(png, info);
		for (int pass = png_set_interlace_handling(png); pass > 0; --pass)
			for (int y = 0; y < h; ++y)
				png_write_row(png, (png_bytep) line.data());
		png_write_end(png, info);
		png_destroy_write_struct(&png, &info);
		REQUIRE(fclose(fh) == 0);
		return f;
	}

	// grey, in the colors of a print where it has four components; with scans in that many of them
	std::string jpeg(const std::string &file, int w, int h, int components = 3, J_COLOR_SPACE stored = JCS_UNKNOWN,
			 int scans = 0)
	{
		const std::string f = name(file);
		FILE *fh = fopen(f.c_str(), "wb");
		REQUIRE(fh != NULL);
		struct jpeg_compress_struct info;
		struct jpeg_error_mgr err;
		info.err = jpeg_std_error(&err);
		jpeg_create_compress(&info);
		jpeg_stdio_dest(&info, fh);
		info.image_width = w;
		info.image_height = h;
		info.input_components = components;
		info.in_color_space = components == 1 ? JCS_GRAYSCALE : components == 4 ? JCS_CMYK : JCS_RGB;
		jpeg_set_defaults(&info);
		if (stored != JCS_UNKNOWN)
			jpeg_set_colorspace(&info, stored);
		const std::vector<jpeg_scan_info> parts = inScans(scans, info.num_components);
		if (scans)
		{
			info.scan_info = parts.data();
			info.num_scans = parts.size();
		}
		jpeg_start_compress(&info, TRUE);
		Bytes line((size_t) w * components, 0x80);
		JSAMPROW row = line.data();
		while (info.next_scanline < info.image_height)
			jpeg_write_scanlines(&info, &row, 1);
		jpeg_finish_compress(&info);
		jpeg_destroy_compress(&info);
		REQUIRE(fclose(fh) == 0);
		return f;
	}

	/* The first scan has the mean of each block, one for each component. The others
	   have one of the 63 further values of a component each, the last one of a
	   component all that are left. */
	static std::vector<jpeg_scan_info> inScans(int scans, int components)
	{
		std::vector<jpeg_scan_info> all;
		jpeg_scan_info one;
		memset(&one, 0, sizeof(one));
		one.comps_in_scan = components;
		for (int c = 0; c < components; ++c)
			one.component_index[c] = c;
		if (scans)
			all.push_back(one);
		one.comps_in_scan = 1;
		for (int c = 0; scans && c < components; ++c)
		{
			const int own = (scans - 1) / components + (c < (scans - 1) % components ? 1 : 0);
			one.component_index[0] = c;
			for (int i = 1; i <= own; ++i)
			{
				one.Ss = i;
				one.Se = i < own ? i : 63;
				all.push_back(one);
			}
		}
		return all;
	}

	// a camera's file: what it holds, and its directory with one entry
	std::string crw(const std::string &file, const Bytes &body, unsigned type, unsigned length, unsigned at)
	{
		static const char kind[] = "HEAPCCDR";
		const unsigned header = 26;
		Bytes out;
		out.push_back('I');
		out.push_back('I');
		le(out, header, 4);
		out.insert(out.end(), kind, kind + 8);
		out.resize(header, 0);
		append(out, body);
		le(out, 1, 2);
		le(out, type, 2);
		le(out, length, 4);
		le(out, at, 4);
		le(out, body.size(), 4); // where the directory lies
		return write(file, out);
	}

	// one with this picture as its thumbnail
	std::string crw(const std::string &file, int w, int h, int scans = 0)
	{
		const std::string thumb = jpeg(file + ".jpg", w, h, 3, JCS_UNKNOWN, scans);
		Bytes body;
		FILE *fh = fopen(thumb.c_str(), "rb");
		REQUIRE(fh != NULL);
		for (int c; (c = fgetc(fh)) != EOF;)
			body.push_back(c);
		fclose(fh);
		return crw(file, body, 0x2007, body.size(), 0);
	}

	std::string bmp(const std::string &file, int w, int h, int bpp, const Bytes &data)
	{
		Bytes out, colors;
		if (bpp <= 8)
			for (int i = 0; i < 1 << bpp; ++i)
				le(colors, 0x112233, 4);
		const unsigned header = 54 + colors.size();
		out.push_back('B');
		out.push_back('M');
		le(out, header + data.size(), 4);
		le(out, 0, 4);
		le(out, header, 4);
		le(out, 40, 4);
		le(out, w, 4);
		le(out, h, 4);
		le(out, 1, 2);
		le(out, bpp, 2);
		out.resize(54, 0);
		append(out, colors);
		append(out, data);
		return write(file, out);
	}

	std::string svg(const std::string &file, const std::string &size, const std::string &shapes)
	{
		const std::string s = "<svg xmlns=\"http://www.w3.org/2000/svg\" " + size + ">" + shapes + "</svg>";
		return write(file, s.data(), s.size());
	}
};

// One image of a GIF: w pixels a line, each line all of one color of the table.
struct Frame
{
	int w;
	std::vector<int> lines;
	bool interlaced;

	Frame(int width, const std::vector<int> &colors, bool in_four_passes = false) :
		w(width), lines(colors), interlaced(in_four_passes) {}
	Frame(int width, int height, int color) :
		w(width), lines(height, color), interlaced(false) {}
};

// The table has the colors 010203, 111213, 212223 ..., none at all for 0.
Bytes gif(const std::vector<Frame> &frames, int colors)
{
	Bytes out;
	static const char kind[] = "GIF89a";
	out.insert(out.end(), kind, kind + 6);
	le(out, frames[0].w, 2);
	le(out, frames[0].lines.size(), 2);
	out.push_back(colors ? 0x80 | (colors == 2 ? 0 : 1) : 0);
	out.push_back(0);
	out.push_back(0);
	for (int i = 0; i < colors; ++i)
		le(out, (0x030201 + 0x101010 * i), 3);

	for (size_t f = 0; f < frames.size(); ++f)
	{
		const Frame &frame = frames[f];
		out.push_back(',');
		le(out, 0, 4);
		le(out, frame.w, 2);
		le(out, frame.lines.size(), 2);
		out.push_back(frame.interlaced ? 0x40 : 0);

		// Codes of five bits: 0 to 15 a pixel, 16 clears the codes made so
		// far, 17 ends. Cleared after two pixels each they stay that short.
		std::vector<int> codes;
		size_t n = 0;
		for (size_t l = 0; l < frame.lines.size(); ++l)
			for (int x = 0; x < frame.w; ++x, ++n)
			{
				if (n % 2 == 0)
					codes.push_back(16);
				codes.push_back(frame.lines[l]);
			}
		codes.push_back(17);
		Bytes data((codes.size() * 5 + 7) / 8, 0);
		for (size_t bit = 0; bit < codes.size() * 5; ++bit)
			if (codes[bit / 5] >> (bit % 5) & 1)
				data[bit / 8] |= 1 << (bit % 8);

		out.push_back(4);
		for (size_t i = 0; i < data.size(); i += 255)
		{
			const size_t part = data.size() - i < 255 ? data.size() - i : 255;
			out.push_back(part);
			out.insert(out.end(), data.begin() + i, data.begin() + i + part);
		}
		out.push_back(0);
	}
	out.push_back(';');
	return out;
}

jmp_buf jpeg_failed;

void jpegFails(j_common_ptr)
{
	longjmp(jpeg_failed, 1);
}

// What the library would keep of the scans; only the header is read.
uint64_t keptOf(const std::string &name)
{
	FILE *fh = fopen(name.c_str(), "rb");
	REQUIRE(fh != NULL);
	struct jpeg_decompress_struct info;
	struct jpeg_error_mgr err;
	info.err = jpeg_std_error(&err);
	jpeg_create_decompress(&info);
	jpeg_stdio_src(&info, fh);
	jpeg_read_header(&info, TRUE);
	const uint64_t kept = picJpegMemory(&info);
	jpeg_destroy_decompress(&info);
	fclose(fh);
	return kept;
}

// Whether the library starts on it with the limits for a picture whose pixels take that many bytes.
bool startsWithin(const std::string &name, size_t pixels)
{
	FILE *fh = fopen(name.c_str(), "rb");
	REQUIRE(fh != NULL);
	struct jpeg_decompress_struct info;
	struct jpeg_error_mgr err;
	struct jpeg_progress_mgr progress;
	info.err = jpeg_std_error(&err);
	err.error_exit = jpegFails;
	jpeg_create_decompress(&info);
	const bool failed = setjmp(jpeg_failed) != 0;
	if (!failed)
	{
		jpeg_stdio_src(&info, fh);
		jpeg_read_header(&info, TRUE);
		picJpegLimit(&info, &progress, pixels);
		jpeg_start_decompress(&info);
	}
	jpeg_destroy_decompress(&info);
	fclose(fh);
	return !failed;
}

// Writes another size into the header of a JPEG.
void nameSize(const std::string &name, int w, int h)
{
	FILE *fh = fopen(name.c_str(), "r+b");
	REQUIRE(fh != NULL);
	int c = 0;
	for (int last = 0; c != EOF && (last != 0xff || c < 0xc0 || c > 0xc2); )
	{
		last = c;
		c = fgetc(fh);
	}
	REQUIRE(c != EOF);
	const unsigned char size[] = { (unsigned char) (h >> 8), (unsigned char) h, (unsigned char) (w >> 8), (unsigned char) w };
	REQUIRE(fseek(fh, 3, SEEK_CUR) == 0);
	REQUIRE(fwrite(size, 1, 4, fh) == 4);
	REQUIRE(fclose(fh) == 0);
}

const char kRed[] = "<rect width=\"100\" height=\"100\" fill=\"#ff0000\"/>";

std::string repeated(const std::string &text, int times)
{
	std::string all;
	for (; times > 0; --times)
		all += text;
	return all;
}

size_t sizeOf(const NSVGpaint &paint)
{
	const bool gradient = paint.type == NSVG_PAINT_LINEAR_GRADIENT || paint.type == NSVG_PAINT_RADIAL_GRADIENT;
	return gradient ? sizeof(NSVGgradient) + (paint.gradient->nstops - 1) * sizeof(NSVGgradientStop) : 0;
}

// Whether an SVG is read with that much memory, and what the drawing then takes.
bool readSvg(const std::string &name, size_t memory, size_t *size = NULL)
{
	NSVGimage *image = nsvgParseFromFile(name.c_str(), "px", 96, memory);
	if (image == NULL)
		return false;
	if (size != NULL)
	{
		*size = sizeof(NSVGimage);
		for (const NSVGshape *shape = image->shapes; shape != NULL; shape = shape->next)
		{
			*size += sizeof(NSVGshape) + sizeOf(shape->fill) + sizeOf(shape->stroke);
			for (const NSVGpath *path = shape->paths; path != NULL; path = path->next)
				*size += sizeof(NSVGpath) + path->npts * 2 * sizeof(float);
		}
	}
	nsvgDelete(image);
	return true;
}

} // namespace

TEST_CASE("A picture is decoded up to the size whose bytes an int counts", "[picsize]")
{
	CHECK(picSizeOk(1, 1));
	CHECK(picSizeOk(1920, 1080));
	CHECK(picSizeOk(23170, 23170));
	CHECK(picSizeOk(65535, 1));
	CHECK(picSizeOk(1, 65535));
	CHECK(picSizeOk(65535, 8192));

	CHECK_FALSE(picSizeOk(0, 1));
	CHECK_FALSE(picSizeOk(1, 0));
	CHECK_FALSE(picSizeOk(-20, -10));
	CHECK_FALSE(picSizeOk(INT_MIN, 1));
	CHECK_FALSE(picSizeOk(65536, 1));
	CHECK_FALSE(picSizeOk(1, 65536));
	CHECK_FALSE(picSizeOk(65535, 8193));
	CHECK_FALSE(picSizeOk(23171, 23171));
	CHECK_FALSE(picSizeOk(32768, 32768)); // four bytes each are 0 as an int
	CHECK_FALSE(picSizeOk(65536, 65536));
	CHECK_FALSE(picSizeOk(INT_MAX, INT_MAX));
}

TEST_CASE("A step on a side scaled to another stays on it for the longest sides", "[picsize]")
{
	CHECK(picScaled(0, 10, 4) == 0);
	CHECK(picScaled(3, 10, 4) == 7);
	CHECK(picScaled(4, 10, 4) == 10);
	CHECK(picScaled(40000, 65535, 50000) == 52428);
	CHECK(picScaled(65535, 65535, 65535) == 65535);
}

TEST_CASE("The colors summed up for a pixel of a picture scaled down fit 32 bits", "[picsize]")
{
	// the largest value of a color, and of one that counts by its alpha
	const unsigned kinds[] = { 255, 255 * 255 };
	const int sizes[][4] = {
		{ 4200, 4200, 1, 1 }, { 23170, 23170, 1, 1 }, { 65535, 8192, 1, 1 }, { 8192, 65535, 1, 1 },
		{ 23170, 23170, 5, 5 }, { 65535, 8192, 1, 2 }, { 8192, 65535, 2, 1 },
	};
	for (size_t k = 0; k < 2; ++k)
	{
		const unsigned largest = kinds[k];
		CAPTURE(largest);
		CHECK(picLineStep(20, 10, 200, 100, largest) == 1);
		CHECK(picLineStep(6000, 4000, 1280, 720, largest) == 1);
		CHECK(picLineStep(6000, 4000, 30, 20, largest) == 1);
		for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
		{
			CAPTURE(i);
			const int *s = sizes[i];
			const int step = picLineStep(s[0], s[1], s[2], s[3], largest);
			CHECK(step > 1);
			// the most pixels that become one, with those on its edges that count for the next as well
			const uint64_t w = std::min(s[0], s[0] / s[2] + 2), h = std::min(s[1], s[1] / s[3] + 2);
			CHECK((h + step - 1) / step * w * largest <= UINT32_MAX);
		}
	}
}

TEST_CASE("A new buffer takes the place of the old one only when it could be made", "[picsize]")
{
	unsigned char *const old = (unsigned char *) malloc(1);
	unsigned char *buffer = old;
	CHECK_FALSE(picNewBuffer(&buffer, 32768, 32768, 4));
	CHECK(buffer == old);
	CHECK_FALSE(picNewBuffer(&buffer, 0, 10, 3));
	CHECK(buffer == old);

	REQUIRE(picNewBuffer(&buffer, 20, 10, 3));
	CHECK(buffer != old);
	memset(buffer, 0, 20 * 10 * 3);
	free(buffer);
}

TEST_CASE("Every loader stays in the buffer made for the size it gave", "[picsize]")
{
	Dir dir;
	const std::vector<Frame> one(1, Frame(20, 10, 1));

	SECTION("PNG")
	{
		const Picture p = decode(fh_png_getsize, fh_png_load, dir.png("a.png", 20, 10));
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "ff8080");
	}
	SECTION("PNG with alpha")
	{
		const Picture p = decode(fh_png_getsize, loadPngExt, dir.png("a.png", 20, 10, true), "", 4);
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "ff808080");
	}
	SECTION("GIF")
	{
		const Picture p = decode(fh_gif_getsize, fh_gif_load, dir.write("a.gif", gif(one, 4)));
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "111213");
	}
	SECTION("JPEG")
	{
		const Picture p = decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("a.jpg", 20, 10));
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "808080");
	}
	SECTION("JPEG in shades of grey")
	{
		const Picture p = decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("a.jpg", 20, 10, 1));
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "808080");
	}
	SECTION("CRW")
	{
		const Picture p = decode(fh_crw_getsize, fh_crw_load, dir.crw("a.crw", 20, 10));
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "808080");
	}
	SECTION("BMP")
	{
		const Picture p = decode(fh_bmp_getsize, fh_bmp_load, dir.bmp("a.bmp", 20, 10, 24, Bytes(600, 0x12)));
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "121212");
	}
	SECTION("SVG")
	{
		const Picture p = decode(fh_svg_getsize, loadSvgExt,
					 dir.svg("a.svg", "width=\"20\" height=\"10\"", kRed), "", 4);
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "ff0000ff");
	}
}

TEST_CASE("A file replaced by a larger picture after its size was read keeps to the buffer", "[picsize]")
{
	Dir dir;

	SECTION("PNG")
	{
		const std::string larger = dir.png("b.png", 200, 100);
		CHECK(decode(fh_png_getsize, fh_png_load, larger).load == FH_ERROR_OK);
		const Picture p = decode(fh_png_getsize, fh_png_load, dir.png("a.png", 20, 10), larger);
		CHECK(p.load == FH_ERROR_FORMAT);
		CHECK(p.kept);
	}
	SECTION("PNG with alpha")
	{
		const Picture p = decode(fh_png_getsize, loadPngExt, dir.png("a.png", 20, 10, true),
					 dir.png("b.png", 200, 100, true), 4);
		CHECK(p.load == FH_ERROR_FORMAT);
		CHECK(p.kept);
	}
	SECTION("GIF")
	{
		const Picture p = decode(fh_gif_getsize, fh_gif_load,
					 dir.write("a.gif", gif(std::vector<Frame>(1, Frame(20, 10, 1)), 4)),
					 dir.write("b.gif", gif(std::vector<Frame>(1, Frame(200, 100, 1)), 4)));
		CHECK(p.load == FH_ERROR_FORMAT);
		CHECK(p.kept);
	}
	SECTION("JPEG, which gets a new buffer")
	{
		const Picture p = decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("a.jpg", 20, 10), dir.jpeg("b.jpg", 200, 100));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.w == 200);
		CHECK(p.h == 100);
		CHECK(p.kept);
		CHECK(p.at(199, 99) == "808080");
	}
	SECTION("CRW, which gets a new buffer")
	{
		const Picture p = decode(fh_crw_getsize, fh_crw_load, dir.crw("a.crw", 20, 10), dir.crw("b.crw", 200, 100));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.w == 200);
		CHECK(p.h == 100);
		CHECK(p.kept);
		CHECK(p.at(199, 99) == "808080");
	}
	SECTION("BMP, which is read in the size given")
	{
		const Picture p = decode(fh_bmp_getsize, fh_bmp_load, dir.bmp("a.bmp", 20, 10, 24, Bytes(600, 0x12)),
					 dir.bmp("b.bmp", 200, 100, 24, Bytes(60000, 0x12)));
		CHECK(p.kept);
	}
	SECTION("SVG, which is drawn in the size given")
	{
		const std::string small = dir.svg("a.svg", "width=\"20\" height=\"10\"", kRed);
		const std::string larger = dir.svg("b.svg", "width=\"200\" height=\"100\"", kRed);
		Picture p = decode(fh_svg_getsize, loadSvgExt, small, larger, 4);
		CHECK(p.kept);
		CHECK(p.at(9, 9) == "ff0000ff");
		p = decode(fh_svg_getsize, fh_svg_load, small, larger);
		CHECK(p.kept);
		CHECK(p.at(9, 9) == "ff0000");
	}
}

TEST_CASE("A file replaced by a smaller picture is given its own size", "[picsize]")
{
	Dir dir;
	Picture p = decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("a.jpg", 200, 100), dir.jpeg("b.jpg", 20, 10));
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.w == 20);
	CHECK(p.h == 10);
	CHECK(p.kept);
	p = decode(fh_crw_getsize, fh_crw_load, dir.crw("a.crw", 200, 100), dir.crw("b.crw", 20, 10));
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.w == 20);
	CHECK(p.h == 10);
	CHECK(p.kept);
}

TEST_CASE("A slim picture scaled down for a small screen keeps to the buffer", "[picsize]")
{
	// the factor worked out from the scaled sides is another than the first
	Dir dir;
	Picture p = decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("a.jpg", 7, 10000), "", 3, 700);
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.kept);
	CHECK(p.at(0, 0) == "808080");
	CHECK(p.at(p.w - 1, p.h - 1) == "808080");
	p = decode(fh_crw_getsize, fh_crw_load, dir.crw("a.crw", 7, 10000), "", 3, 700);
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.kept);
	CHECK(p.at(0, 0) == "808080");
	CHECK(p.at(p.w - 1, p.h - 1) == "808080");
}

TEST_CASE("A JPEG in the colors of a print has no size, as it is not decoded", "[picsize]")
{
	Dir dir;
	CHECK(decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("a.jpg", 20, 10, 4)).size == FH_ERROR_FORMAT);
	CHECK(decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("b.jpg", 20, 10, 4, JCS_YCCK)).size == FH_ERROR_FORMAT);
	CHECK(decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("c.jpg", 20, 10, 3, JCS_RGB)).at(19, 9) == "808080");
}

TEST_CASE("A JPEG in more scans than programs write is not decoded", "[picsize]")
{
	Dir dir;
	const struct { int scans; bool read; } files[] = {
		{ 4, true }, { 14, true }, { picJpegScans, true }, { picJpegScans + 1, false }, { 190, false },
	};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
	{
		CAPTURE(files[i].scans);
		const Picture jpeg = decode(fh_jpeg_getsize, fh_jpeg_load, dir.jpeg("a.jpg", 40, 30, 3, JCS_UNKNOWN, files[i].scans));
		const Picture crw = decode(fh_crw_getsize, fh_crw_load, dir.crw("a.crw", 40, 30, files[i].scans));
		CHECK(jpeg.size == FH_ERROR_OK);
		CHECK((jpeg.load == FH_ERROR_OK) == files[i].read);
		CHECK((crw.load == FH_ERROR_OK) == files[i].read);
		CHECK(jpeg.at(39, 29) == (files[i].read ? "808080" : ""));
		CHECK(crw.at(39, 29) == (files[i].read ? "808080" : ""));
	}
}

TEST_CASE("A JPEG in several scans is only put together where there is the memory", "[picsize]")
{
	Dir dir;
	const std::string name = dir.jpeg("a.jpg", 400, 300, 3, JCS_UNKNOWN, 10);
	CHECK(picFreeMemory() > 0);
	CHECK(startsWithin(name, 0));
	CHECK_FALSE(startsWithin(name, (size_t) -1));
	CHECK(keptOf(name) == (50 * 38 + 2 * 25 * 19) * 64 * sizeof(JCOEF));

	// whole blocks up to the sampling factors: three across and down are kept as four
	CHECK(keptOf(dir.jpeg("c.jpg", 17, 17, 3, JCS_UNKNOWN, 10)) == (4 * 4 + 2 * 2 * 2) * 64 * sizeof(JCOEF));

	// nothing is kept of a picture in one scan
	const std::string one = dir.jpeg("b.jpg", 400, 300);
	CHECK(startsWithin(one, (size_t) -1));
	CHECK(keptOf(one) == 0);

	// more than 32 bits can count; this one is never decoded here
	nameSize(name, 65500, 65500);
	CHECK(keptOf(name) == (8188ULL * 8188 + 2 * 4094ULL * 4094) * 64 * sizeof(JCOEF));
}

TEST_CASE("A CRW directory that names itself as its part has no picture", "[picsize]")
{
	Dir dir;
	int x = 0, y = 0;
	CHECK(fh_crw_getsize(dir.crw("a.crw", Bytes(), 0x2800, 16, 0).c_str(), &x, &y, INT_MAX, INT_MAX) == FH_ERROR_FORMAT);
}

TEST_CASE("A PNG keeps what it marks as transparent without an alpha channel", "[picsize]")
{
	Dir dir;

	SECTION("in its palette, with one pixel to the byte or four")
	{
		const Bytes lines[] = { { 0, 1, 2, 3 }, { 0x1b } };
		for (int i = 0; i < 4; ++i)
		{
			CAPTURE(i);
			const Picture p = decode(fh_png_getsize, loadPngExt,
						 dir.png("a.png", 4, 3, i % 2 ? 2 : 8, PNG_COLOR_TYPE_PALETTE, lines[i % 2],
							 [](png_structp png, png_infop info)
				{
					png_color colors[] = { { 0xff, 0, 0 }, { 0, 0xff, 0 }, { 0, 0, 0 }, { 0xff, 0xff, 0xff } };
					png_byte alpha[] = { 0x00, 0x80 };
					png_set_PLTE(png, info, colors, 4);
					png_set_tRNS(png, info, alpha, 2, NULL);
				}, i >= 2), "", 4);
			CHECK(p.kept);
			CHECK(p.at(0, 2) == "ff000000");
			CHECK(p.at(1, 2) == "00ff0080");
			CHECK(p.at(2, 2) == "000000ff");
			CHECK(p.at(3, 2) == "ffffffff");
		}
	}
	SECTION("as one level of gray")
	{
		// the same three levels with 8 and with 4 bits
		const Bytes lines[] = { { 0x00, 0x77, 0xff }, { 0x07, 0xf0 } };
		for (int i = 0; i < 2; ++i)
		{
			CAPTURE(i);
			const Picture p = decode(fh_png_getsize, loadPngExt,
						 dir.png("a.png", 3, 2, i ? 4 : 8, PNG_COLOR_TYPE_GRAY, lines[i],
							 [](png_structp png, png_infop info)
				{
					png_color_16 level = png_color_16();
					level.gray = png_get_bit_depth(png, info) == 4 ? 0x7 : 0x77;
					png_set_tRNS(png, info, NULL, 0, &level);
				}), "", 4);
			CHECK(p.kept);
			CHECK(p.at(0, 1) == "000000ff");
			CHECK(p.at(1, 1) == "77777700");
			CHECK(p.at(2, 1) == "ffffffff");
		}
	}
	SECTION("as one color, all 8 or 16 bits of it")
	{
		// the second pixel differs from it in a single bit of its green
		const Bytes lines[] = {
			{ 0x10, 0x30, 0x50, 0x10, 0x31, 0x50 },
			{ 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x10, 0x20, 0x30, 0x41, 0x50, 0x60 },
		};
		const char *const other[] = { "103150ff", "103050ff" };
		for (int i = 0; i < 2; ++i)
		{
			CAPTURE(i);
			const Picture p = decode(fh_png_getsize, loadPngExt,
						 dir.png("a.png", 2, 2, i ? 16 : 8, PNG_COLOR_TYPE_RGB, lines[i],
							 [](png_structp png, png_infop info)
				{
					const bool wide = png_get_bit_depth(png, info) == 16;
					png_color_16 color = png_color_16();
					color.red = wide ? 0x1020 : 0x10;
					color.green = wide ? 0x3040 : 0x30;
					color.blue = wide ? 0x5060 : 0x50;
					png_set_tRNS(png, info, NULL, 0, &color);
				}), "", 4);
			CHECK(p.kept);
			CHECK(p.at(0, 1) == "10305000");
			CHECK(p.at(1, 1) == other[i]);
		}
	}
}

TEST_CASE("A gray PNG with an alpha channel is read, whatever its depth and the order of its lines", "[picsize]")
{
	Dir dir;
	const Bytes lines[] = { { 0x80, 0x40, 0x20, 0xff }, { 0x80, 0, 0x40, 0, 0x20, 0, 0xff, 0xff } };
	for (int i = 0; i < 4; ++i)
	{
		CAPTURE(i);
		const Picture p = decode(fh_png_getsize, loadPngExt,
					 dir.png("a.png", 2, 2, i % 2 ? 16 : 8, PNG_COLOR_TYPE_GRAY_ALPHA, lines[i % 2],
						 NULL, i >= 2), "", 4);
		CHECK(p.kept);
		CHECK(p.at(0, 1) == "80808040");
		CHECK(p.at(1, 1) == "202020ff");
	}
}

TEST_CASE("A PNG in which nothing is transparent is read without an alpha channel", "[picsize]")
{
	Dir dir;
	CHECK(decode(fh_png_getsize, loadPngExtRgb, dir.png("a.png", 20, 10)).at(19, 9) == "ff8080");
	CHECK(decode(fh_png_getsize, loadPngExtRgb,
		     dir.png("b.png", 2, 2, 8, PNG_COLOR_TYPE_GRAY, { 0x00, 0x40 })).at(1, 1) == "404040");
	CHECK(decode(fh_png_getsize, loadPngExtRgb,
		     dir.png("c.png", 2, 2, 8, PNG_COLOR_TYPE_PALETTE, { 0, 1 },
			     [](png_structp png, png_infop info)
		{
			png_color colors[] = { { 0xff, 0, 0 }, { 0, 0x80, 0xff } };
			png_set_PLTE(png, info, colors, 2);
		})).at(1, 1) == "0080ff");
}

TEST_CASE("The padding of a monochrome BMP line does not count as a pixel", "[picsize]")
{
	Dir dir;
	Bytes data;
	for (int i = 0; i < 4; ++i)
		le(data, i % 2 ? 0x00 : 0x80, 4);
	// that it stays out of the buffer for the line shows only with the address sanitizer
	const Picture p = decode(fh_bmp_getsize, fh_bmp_load, dir.bmp("a.bmp", 1, 4, 1, data));
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.kept);
	// the lowest line comes first
	CHECK(p.at(0, 3) == "ffffff");
	CHECK(p.at(0, 2) == "000000");
	CHECK(p.at(0, 1) == "ffffff");
	CHECK(p.at(0, 0) == "000000");
}

TEST_CASE("A GIF gives its first image", "[picsize]")
{
	Dir dir;
	std::vector<Frame> frames(1, Frame(20, 10, 1));

	SECTION("before a larger one")
	{
		frames.push_back(Frame(200, 100, 2));
		const Picture p = decode(fh_gif_getsize, fh_gif_load, dir.write("a.gif", gif(frames, 4)));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.kept);
		CHECK(p.at(19, 9) == "111213");
	}
	SECTION("before one of the same size")
	{
		frames.push_back(Frame(20, 10, 2));
		const Picture p = decode(fh_gif_getsize, fh_gif_load, dir.write("a.gif", gif(frames, 4)));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.at(19, 9) == "111213");
	}
	SECTION("in black where its table has no such color")
	{
		frames[0].lines[9] = 8;
		const Picture p = decode(fh_gif_getsize, fh_gif_load, dir.write("a.gif", gif(frames, 2)));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.at(19, 8) == "111213");
		CHECK(p.at(19, 9) == "000000");
	}
	SECTION("and none without a table")
	{
		CHECK(decode(fh_gif_getsize, fh_gif_load, dir.write("a.gif", gif(frames, 0))).load == FH_ERROR_FORMAT);
	}
}

TEST_CASE("An interlaced GIF gives its lines from the top down", "[picsize]")
{
	Dir dir;
	const int heights[] = { 1, 2, 3, 5, 8, 9, 17 };
	for (size_t n = 0; n < sizeof(heights) / sizeof(heights[0]); ++n)
	{
		const int h = heights[n];
		CAPTURE(h);
		// line y in color y % 4, in the order the file holds the lines
		std::vector<int> lines;
		const int first[] = { 0, 4, 2, 1 }, step[] = { 8, 8, 4, 2 };
		for (int pass = 0; pass < 4; ++pass)
			for (int y = first[pass]; y < h; y += step[pass])
				lines.push_back(y % 4);
		const std::vector<Frame> frames(1, Frame(6, lines, true));
		const Picture p = decode(fh_gif_getsize, fh_gif_load, dir.write("a.gif", gif(frames, 4)));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.kept);
		const char *const colors[] = { "010203", "111213", "212223", "313233" };
		for (int y = 0; y < h; ++y)
		{
			CAPTURE(y);
			CHECK(p.at(0, y) == colors[y % 4]);
			CHECK(p.at(5, y) == colors[y % 4]);
		}
	}
}

TEST_CASE("An SVG is given to the viewer in three bytes a pixel, on black", "[picsize]")
{
	Dir dir;
	const Picture p = decode(fh_svg_getsize, fh_svg_load,
				 dir.svg("a.svg", "width=\"30\" height=\"20\"",
					 "<rect width=\"10\" height=\"20\" fill=\"#ff8040\"/>"
					 "<rect x=\"10\" width=\"10\" height=\"20\" fill=\"#ff8040\" fill-opacity=\"0.5\"/>"));
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.kept);
	CHECK(p.w == 30);
	CHECK(p.h == 20);
	CHECK(p.at(5, 0) == "ff8040");
	CHECK(p.at(5, 19) == "ff8040");
	const std::string half = p.at(15, 10);
	CHECK(half.substr(0, 1) == "7");
	CHECK(half.substr(2, 1) == "3");
	CHECK(p.at(29, 19) == "000000");
}

TEST_CASE("An SVG with a reference that has no end is drawn without what it names", "[picsize]")
{
	// that nothing behind the text of the file is read shows only with the address sanitizer
	Dir dir;
	const std::string svg = "<svg width=\"20\" height=\"10\"><rect width=\"20\" height=\"10\" fill=\"url(#a\"/>";
	const Picture p = decode(fh_svg_getsize, fh_svg_load, dir.write("a.svg", svg.data(), svg.size()));
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.kept);
	CHECK(p.at(19, 9) == "000000");
}

TEST_CASE("A gradient in an SVG keeps to the colors it has", "[picsize]")
{
	Dir dir;
	const std::string size = "width=\"20\" height=\"10\"", rect = "<rect width=\"20\" height=\"10\" fill=\"url(#a)\"/>";

	SECTION("of which there is only one")
	{
		const Picture p = decode(fh_svg_getsize, fh_svg_load,
					 dir.svg("a.svg", size, "<linearGradient id=\"a\"><stop offset=\"0\" stop-color=\"#ff8040\"/>"
						 "</linearGradient>" + rect));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.at(0, 0) == "ff8040");
		CHECK(p.at(10, 5) == "ff8040");
		CHECK(p.at(19, 9) == "ff8040");
	}
	SECTION("where its place cannot be worked out")
	{
		const char *const kinds[] = { "linearGradient", "radialGradient" };
		for (size_t i = 0; i < 2; ++i)
		{
			const std::string kind = kinds[i];
			CAPTURE(kind);
			const Picture p = decode(fh_svg_getsize, fh_svg_load,
						 dir.svg("a.svg", size, "<" + kind + " id=\"a\" gradientTransform=\"translate(1e39)\">"
							 "<stop offset=\"0\" stop-color=\"#ff8040\"/><stop offset=\"1\" stop-color=\"#000000\"/>"
							 "</" + kind + ">" + rect));
			CHECK(p.load == FH_ERROR_OK);
			CHECK(p.at(19, 9) == "ff8040");
		}
	}
}

TEST_CASE("An SVG that names a size no picture has is not read", "[picsize]")
{
	Dir dir;
	const char *const sizes[] = {
		"width=\"32768\" height=\"32768\"", "width=\"65536\" height=\"1\"", "width=\"1\" height=\"1e30\"",
		"width=\"0.5\" height=\"10\"", "width=\"-20\" height=\"-10\"", "width=\"nan\" height=\"10\"",
	};
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
	{
		CAPTURE(sizes[i]);
		const Picture p = decode(fh_svg_getsize, fh_svg_load, dir.svg("a.svg", sizes[i], ""));
		CHECK(p.size != FH_ERROR_OK);
	}
	int x = 0, y = 0;
	CHECK(fh_svg_getsize(dir.name("none.svg").c_str(), &x, &y, 0, 0) != FH_ERROR_OK);
}

TEST_CASE("An SVG is drawn in the size asked for", "[picsize]")
{
	Dir dir;
	const std::string f = dir.svg("a.svg", "width=\"30\" height=\"10\"", kRed);
	const int sides[][2] = { { 41, 29 }, { 1, 1 }, { 7, 333 } };
	for (size_t i = 0; i < sizeof(sides) / sizeof(sides[0]); ++i)
	{
		CAPTURE(i);
		int x = sides[i][0], y = sides[i][1], bpp = 0;
		Bytes pixels((size_t) x * y * 4, 0);
		unsigned char *buffer = pixels.data();
		REQUIRE(svg_load_ext(f.c_str(), &buffer, &x, &y, &bpp) == FH_ERROR_OK);
		CHECK(x == sides[i][0]);
		CHECK(y == sides[i][1]);
		CHECK(buffer == pixels.data());
		CHECK(pixels[pixels.size() - 4] == 0xff);
		CHECK(pixels[pixels.size() - 1] == 0xff);
	}
}

TEST_CASE("Reading an SVG keeps to the memory it is given", "[picsize]")
{
	const std::string shape = "<path d=\"M1 1h1\"/>", stop = "<stop offset=\"0.5\" stop-color=\"#ff8040\"/>";
	const std::string stops = "<linearGradient id=\"a\">" + repeated(stop, 100) + "</linearGradient>";
	const struct
	{
		const char *what;
		std::string text;
		size_t beside;	// what the reader keeps beside the drawing at the least
	} files[] = {
		{ "text that is not drawn", "<desc>" + repeated("nothing ", 10000) + "</desc>" + repeated(shape, 100), 0 },
		{ "shapes", repeated(shape, 5000), 0 },
		{ "paths of a shape", "<path d=\"" + repeated("M1 1h1z", 10000) + "\"/>", 0 },
		// its points are put together in one place and then copied to the drawing
		{ "lines of a path", "<path d=\"M1 1" + repeated("h1", 30000) + "\"/>", 30000 * 3 * 2 * sizeof(float) },
		{ "gradients of shapes", stops + repeated("<path fill=\"url(#a)\" stroke=\"url(#a)\" d=\"M1 1h1\"/>", 1000), 0 },
		// each has its name and one it can refer to, of 64 characters
		{ "gradients", repeated("<linearGradient id=\"b\"/>", 5000), 5000 * 2 * 64 },
		{ "stops of a gradient", "<linearGradient>" + repeated(stop, 5000) + "</linearGradient>", 5000 * sizeof(NSVGgradientStop) },
	};
	Dir dir;
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
	{
		CAPTURE(files[i].what);
		const std::string f = dir.svg("a.svg", "width=\"20\" height=\"10\"", files[i].text);
		size_t held = 0;
		REQUIRE(readSvg(f, (size_t) -1, &held));
		held += files[i].text.size() + files[i].beside;
		CHECK_FALSE(readSvg(f, files[i].text.size()));
		CHECK_FALSE(readSvg(f, held));
		CHECK(readSvg(f, held * 4));
	}
}

TEST_CASE("An SVG is only read where its drawing leaves enough of the memory", "[picsize]")
{
	Dir dir;
	// each dot counts as a number, and so as the end of a line
	const std::string f = dir.svg("a.svg", "width=\"20\" height=\"10\"", "<path d=\"M1 1h" + std::string(1000000, '.') + "\"/>");
	size_t size = 0;
	REQUIRE(readSvg(f, (size_t) -1, &size));
	CHECK(size > 20 * 1024 * 1024);
	int x = 0, y = 0, bpp = 0;
	CHECK(fh_svg_getsize(f.c_str(), &x, &y, 0, 0) == FH_ERROR_OK);

	/* With pixels that leave 20 MB free, and with twice as many, more than there is
	   memory for. Both sides are negative: the number of pixels is the same, and
	   should the file be read nevertheless, none of them is written. */
	const int lines = (picFreeMemory() - 20 * 1024 * 1024) / (4096 * 4);
	for (int times = 1; times <= 2; ++times)
	{
		CAPTURE(times);
		unsigned char *none = NULL;
		x = -4096;
		y = -lines * times;
		CHECK(svg_load_ext(f.c_str(), &none, &x, &y, &bpp) == FH_ERROR_FORMAT);
	}
}

TEST_CASE("An SVG that takes too much to draw is given up", "[picsize]")
{
	Dir dir;
	const std::string size = "width=\"64\" height=\"64\"", line = "<path fill=\"none\" stroke=\"#ff0000\" ";
	std::string edges = line + "stroke-dasharray=\"0.02 0.02\" d=\"M4 4";
	for (int i = 0; i < 200; ++i)
		edges += "L60 60L4 4";
	const std::string drawings[] = {
		line + "stroke-dasharray=\"1e-6 1e-6\" d=\"M4 4L60 60\"/>",
		line + "stroke-width=\"1e7\" stroke-linecap=\"round\" stroke-dasharray=\"0.02 0.02\" d=\"M0 1e20L1e9 1e20\"/>",
		line + "stroke-dasharray=\"3e38 3e38\" stroke-dashoffset=\"-1\" d=\"M4 4L60 60\"/>",
		edges + "\"/>",
	};
	for (size_t i = 0; i < sizeof(drawings) / sizeof(drawings[0]); ++i)
	{
		CAPTURE(i);
		CHECK(decode(fh_svg_getsize, fh_svg_load, dir.svg("a.svg", size, drawings[i])).load != FH_ERROR_OK);
	}

	// a shape is drawn with 150000 edges, and given up with twice as many
	const std::string saw = "<path transform=\"scale(1 0.0002)\" fill=\"#ff0000\" d=\"M4 9";
	CHECK(decode(fh_svg_getsize, fh_svg_load, dir.svg("d.svg", size, saw + repeated("l9 1l-9 1", 75000) + "\"/>")).load == FH_ERROR_OK);
	CHECK(decode(fh_svg_getsize, fh_svg_load, dir.svg("d.svg", size, saw + repeated("l9 1l-9 1", 150000) + "\"/>")).load != FH_ERROR_OK);

	// round ends and corners have a limit of their own, so this one is drawn
	CHECK(decode(fh_svg_getsize, fh_svg_load,
		     dir.svg("b.svg", size, line + "stroke-width=\"1e8\" stroke-linecap=\"round\" stroke-linejoin=\"round\""
			     " d=\"M4 4L60 60L4 60\"/>")).load == FH_ERROR_OK);

	// a drawing with dashes and round ends that can be seen
	const Picture p = decode(fh_svg_getsize, fh_svg_load,
				 dir.svg("c.svg", size, line + "stroke-width=\"8\" stroke-linecap=\"round\" stroke-dasharray=\"8 16\""
					 " d=\"M8 32L60 32\"/>"));
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.at(12, 32) == "ff0000");
	CHECK(p.at(24, 32) == "000000");
	CHECK(p.at(36, 32) == "ff0000");
}

TEST_CASE("A transformation in an SVG that is not complete is left out", "[picsize]")
{
	Dir dir;
	const std::string size = "width=\"30\" height=\"10\"", rect = "<rect width=\"10\" height=\"10\" fill=\"#ff0000\"/></g>";
	const char *const lists[] = {
		"translate(10)", "matrix(1 0 0 1 10 0)", "translate(10) scale", "translate(10) scale(", "translate(10) scale(2",
		"scale() translate(10)", "scale(2 2 2) translate(10)", "matrix(2 0 0 2 0) translate(10)",
		"rotate(90 5 5 5) translate(10)", "rotate(90 5) translate(10)", "skewX(45 45) translate(10)", "translate(10) rotate(",
	};
	for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); ++i)
	{
		CAPTURE(lists[i]);
		const Picture p = decode(fh_svg_getsize, fh_svg_load,
					 dir.svg("a.svg", size, "<g transform=\"" + std::string(lists[i]) + "\">" + rect));
		CHECK(p.load == FH_ERROR_OK);
		CHECK(p.at(9, 5) == "000000");
		CHECK(p.at(10, 0) == "ff0000");
		CHECK(p.at(19, 9) == "ff0000");
		CHECK(p.at(20, 5) == "000000");
	}

	// many of them, one behind the other
	std::string many = "<g transform=\"translate(10) ";
	for (int i = 0; i < 400000; ++i)
		many += "scale";
	const Picture p = decode(fh_svg_getsize, fh_svg_load, dir.svg("b.svg", size, many + "\">" + rect));
	CHECK(p.load == FH_ERROR_OK);
	CHECK(p.at(9, 5) == "000000");
	CHECK(p.at(10, 5) == "ff0000");
}

TEST_CASE("An SVG that goes through its gradients too often is not read", "[picsize]")
{
	Dir dir;
	const std::string size = "width=\"20\" height=\"10\"", end = "</linearGradient>",
			  first = "<linearGradient id=\"a\"><stop offset=\"0\" stop-color=\"#ff8040\"/>";
	const struct { int stops, others, shapes; bool read; } files[] = {
		{ 20, 500, 2000, true }, { 6000, 0, 1, false }, { 1000, 0, 1100, false }, { 1, 5000, 5000, false },
	};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
	{
		CAPTURE(i);
		std::string all = first;
		for (int k = 1; k < files[i].stops; ++k)
			all += "<stop offset=\"1\" stop-color=\"#ff8040\"/>";
		all += end;
		for (int k = 0; k < files[i].others; ++k)
			all += "<linearGradient id=\"b\"/>";
		for (int k = 0; k < files[i].shapes; ++k)
			all += "<rect width=\"20\" height=\"10\" fill=\"url(#a)\"/>";
		const Picture p = decode(fh_svg_getsize, fh_svg_load, dir.svg("a.svg", size, all));
		CHECK((p.size == FH_ERROR_OK) == files[i].read);
		CHECK(p.at(10, 5) == (files[i].read ? "ff8040" : ""));
	}
}
