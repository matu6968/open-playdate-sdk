// Copyright (C) 2026 open-playdate-sdk contributors
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "image.h"

#include <png.h>
#include <ctype.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

void image_free(Image *im)
{
	free(im->px);
	memset(im, 0, sizeof *im);
}

void decoded_free(Decoded *d)
{
	free(d->rgba);
	memset(d, 0, sizeof *d);
}

static uint8_t luma_of(uint8_t r, uint8_t g, uint8_t b)
{
	return (uint8_t)(((int)r + (int)g + (int)b) / 3);
}

int image_load_rgba(Image *im, int w, int h, const uint8_t *rgba)
{
	memset(im, 0, sizeof *im);
	im->w = w;
	im->h = h;
	int n = w * h;
	int partial = 0;
	int green = 0;
	for (int i = 0; i < n; i++) {
		uint8_t a = rgba[i * 4 + 3];
		if (a < 128)
			partial = 1;
		uint8_t r = rgba[i * 4], g = rgba[i * 4 + 1], b = rgba[i * 4 + 2];
		if (r < 0x10 && g > 0xef && b < 0x10)
			green = 1;
	}
	if (!partial && green)
		im->has_mask = 1;
	else if (partial)
		im->has_mask = 1;
	im->px = malloc((size_t)n * (im->has_mask ? 2 : 1));
	if (!im->px)
		return -1;
	for (int i = 0; i < n; i++) {
		uint8_t r = rgba[i * 4], g = rgba[i * 4 + 1], b = rgba[i * 4 + 2], a = rgba[i * 4 + 3];
		im->px[i] = luma_of(r, g, b);
		if (im->has_mask) {
			if (!partial) {
				im->px[n + i] = (r < 0x10 && g > 0xef && b < 0x10) ? 0 : 0xff;
			} else {
				im->px[n + i] = a;
			}
		}
	}
	return 0;
}

int image_load_png(Image *im, const char *path, char *err, size_t errlen)
{
	memset(im, 0, sizeof *im);
	png_image png;
	memset(&png, 0, sizeof png);
	png.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_file(&png, path)) {
		snprintf(err, errlen, "png_image_begin_read_from_file() failed for %s: %s",
			 path, png.message);
		return -1;
	}
	png.format = PNG_FORMAT_RGBA;
	size_t n = (size_t)png.width * png.height * 4;
	uint8_t *rgba = malloc(n);
	if (!rgba || !png_image_finish_read(&png, NULL, rgba, 0, NULL)) {
		snprintf(err, errlen, "png_image_finish_read() failed for %s: %s", path, png.message);
		free(rgba);
		png_image_free(&png);
		return -1;
	}
	int rc = image_load_rgba(im, (int)png.width, (int)png.height, rgba);
	free(rgba);
	png_image_free(&png);
	if (rc) {
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	return 0;
}

/* Minimal non-interlaced GIF89a/87a decoder (one or more frames, last frame kept
 * as a full canvas; multi-frame images are packed left-to-right by the caller
 * only when the file is a single canvas). For image tables of separate files
 * each GIF is one image. Animated GIFs become one image of the first frame
 * composited on the logical screen, which matches a single-frame source. */
static int lzw_read(const uint8_t *src, size_t srclen, size_t *bit, int size)
{
	if (*bit + (size_t)size > srclen * 8)
		return -1;
	int code = 0;
	for (int b = 0; b < size; b++) {
		size_t p = *bit + (size_t)b;
		if ((src[p / 8] >> (p % 8)) & 1)
			code |= 1 << b;
	}
	*bit += (size_t)size;
	return code;
}

static int lzw_decode(const uint8_t *src, size_t srclen, int min_code, uint8_t *out, size_t outlen)
{
	int clear = 1 << min_code;
	int eoi = clear + 1;
	int size = min_code + 1;
	int dict_size = eoi + 1;
	uint8_t *dict[4096];
	int dlen[4096];
	memset(dict, 0, sizeof dict);
	for (int i = 0; i < clear; i++) {
		dict[i] = malloc(1);
		dict[i][0] = (uint8_t)i;
		dlen[i] = 1;
	}
	size_t bit = 0, o = 0;
	int prev = -1;
	int rc = -1;
	while (o < outlen) {
		int code = lzw_read(src, srclen, &bit, size);
		if (code < 0)
			break;
		if (code == clear) {
			for (int i = eoi + 1; i < dict_size; i++) {
				free(dict[i]);
				dict[i] = NULL;
			}
			size = min_code + 1;
			dict_size = eoi + 1;
			prev = -1;
			continue;
		}
		if (code == eoi)
			break;
		uint8_t *entry = NULL;
		int elen = 0;
		int owned = 0;
		if (code < dict_size && dict[code]) {
			entry = dict[code];
			elen = dlen[code];
		} else if (code == dict_size && prev >= 0) {
			elen = dlen[prev] + 1;
			entry = malloc((size_t)elen);
			memcpy(entry, dict[prev], (size_t)dlen[prev]);
			entry[elen - 1] = dict[prev][0];
			owned = 1;
		} else {
			goto done;
		}
		if (o + (size_t)elen > outlen)
			goto done;
		memcpy(out + o, entry, (size_t)elen);
		o += (size_t)elen;
		if (prev >= 0 && dict_size < 4096) {
			int nlen = dlen[prev] + 1;
			uint8_t *neu = malloc((size_t)nlen);
			memcpy(neu, dict[prev], (size_t)dlen[prev]);
			neu[nlen - 1] = entry[0];
			dict[dict_size] = neu;
			dlen[dict_size] = nlen;
			dict_size++;
			if (dict_size == (1 << size) && size < 12)
				size++;
		}
		if (owned)
			free(entry);
		prev = code;
	}
	rc = o == outlen ? 0 : -1;
done:
	for (int i = 0; i < 4096; i++)
		free(dict[i]);
	return rc;
}

int image_load_gif(Image *im, const char *path, char *err, size_t errlen)
{
	memset(im, 0, sizeof *im);
	Buf file;
	if (buf_read_file(&file, path, err, errlen))
		return -1;
	const uint8_t *p = file.data;
	size_t n = file.len;
	if (n < 13 || (memcmp(p, "GIF87a", 6) && memcmp(p, "GIF89a", 6))) {
		snprintf(err, errlen, "Image at %s doesn't appear to be a png or a gif", path);
		buf_free(&file);
		return -1;
	}
	int w = p[6] | (p[7] << 8);
	int h = p[8] | (p[9] << 8);
	int gct = (p[10] & 0x80) != 0;
	int gctn = 1 << ((p[10] & 7) + 1);
	size_t i = 13;
	uint8_t gpal[256 * 3];
	memset(gpal, 0, sizeof gpal);
	if (gct) {
		if (i + (size_t)gctn * 3 > n) {
			buf_free(&file);
			snprintf(err, errlen, "bad gif");
			return -1;
		}
		memcpy(gpal, p + i, (size_t)gctn * 3);
		i += (size_t)gctn * 3;
	}
	uint8_t *index = calloc((size_t)w * h, 1);
	uint8_t *alpha = malloc((size_t)w * h);
	if (!index || !alpha) {
		free(index);
		free(alpha);
		buf_free(&file);
		return -1;
	}
	memset(alpha, 255, (size_t)w * h);
	int trans = -1;
	uint8_t pal[256 * 3];
	memcpy(pal, gpal, sizeof pal);
	int got = 0;
	while (i < n) {
		uint8_t b = p[i++];
		if (b == 0x3b)
			break;
		if (b == 0x21) {
			if (i >= n)
				break;
			uint8_t ext = p[i++];
			if (ext == 0xf9 && i + 6 <= n) {
				uint8_t sz = p[i++];
				uint8_t flags = p[i];
				if (sz >= 4 && (flags & 1))
					trans = p[i + 3];
				else
					trans = -1;
				i += sz;
				if (i < n && p[i] == 0)
					i++;
			} else {
				while (i < n) {
					uint8_t sz = p[i++];
					if (sz == 0)
						break;
					i += sz;
				}
			}
			continue;
		}
		if (b != 0x2c) {
			snprintf(err, errlen, "bad gif");
			goto fail;
		}
		if (i + 9 > n)
			goto fail;
		int left = p[i] | (p[i + 1] << 8);
		int top = p[i + 2] | (p[i + 3] << 8);
		int fw = p[i + 4] | (p[i + 5] << 8);
		int fh = p[i + 6] | (p[i + 7] << 8);
		uint8_t pf = p[i + 8];
		i += 9;
		if (pf & 0x80) {
			int cn = 1 << ((pf & 7) + 1);
			if (i + (size_t)cn * 3 > n)
				goto fail;
			memcpy(pal, p + i, (size_t)cn * 3);
			i += (size_t)cn * 3;
		} else {
			memcpy(pal, gpal, sizeof pal);
		}
		if (i >= n)
			goto fail;
		int mincs = p[i++];
		Buf lzw;
		buf_init(&lzw);
		while (i < n) {
			uint8_t sz = p[i++];
			if (sz == 0)
				break;
			if (i + sz > n)
				goto fail;
			buf_add(&lzw, p + i, sz);
			i += sz;
		}
		size_t pixels = (size_t)fw * fh;
		uint8_t *frame = malloc(pixels ? pixels : 1);
		if (!frame || lzw_decode(lzw.data, lzw.len, mincs, frame, pixels)) {
			free(frame);
			buf_free(&lzw);
			snprintf(err, errlen, "bad gif");
			goto fail;
		}
		buf_free(&lzw);
		for (int y = 0; y < fh; y++) {
			for (int x = 0; x < fw; x++) {
				int dx = left + x, dy = top + y;
				if (dx < 0 || dy < 0 || dx >= w || dy >= h)
					continue;
				uint8_t ix = frame[(size_t)y * fw + x];
				size_t di = (size_t)dy * w + dx;
				index[di] = ix;
				alpha[di] = (trans >= 0 && ix == (uint8_t)trans) ? 0 : 255;
			}
		}
		free(frame);
		got = 1;
		break; /* first frame; image tables are separate files or a grid png */
	}
	if (!got) {
		snprintf(err, errlen, "bad gif");
		goto fail;
	}
	uint8_t *rgba = malloc((size_t)w * h * 4);
	if (!rgba)
		goto fail;
	for (int px = 0; px < w * h; px++) {
		uint8_t ix = index[px];
		rgba[px * 4] = pal[ix * 3];
		rgba[px * 4 + 1] = pal[ix * 3 + 1];
		rgba[px * 4 + 2] = pal[ix * 3 + 2];
		rgba[px * 4 + 3] = alpha[px];
	}
	free(index);
	free(alpha);
	buf_free(&file);
	int rc = image_load_rgba(im, w, h, rgba);
	free(rgba);
	return rc;
fail:
	free(index);
	free(alpha);
	buf_free(&file);
	return -1;
}

static int row_masked(const Image *im, int y, int x0, int x1)
{
	if (!im->has_mask)
		return 0;
	const uint8_t *m = im->px + im->w * im->h + y * im->w;
	for (int x = x0; x < x1; x++) {
		if (m[x] > 0x7e)
			return 0;
	}
	return 1;
}

static int col_masked(const Image *im, int x, int y0, int y1)
{
	if (!im->has_mask)
		return 0;
	const uint8_t *m = im->px + im->w * im->h;
	for (int y = y0; y < y1; y++) {
		if (m[y * im->w + x] > 0x7e)
			return 0;
	}
	return 1;
}

static void optimize_rect(const Image *im, int *x, int *y, int *w, int *h)
{
	int x0 = *x, y0 = *y, rw = *w, rh = *h;
	int top = 0;
	while (top < rh && row_masked(im, y0 + top, x0, x0 + rw))
		top++;
	y0 += top;
	int bottom_y = (rh - top) + y0;
	int kept_h;
	do {
		kept_h = bottom_y;
		bottom_y = kept_h - 1;
		if (bottom_y <= y0)
			break;
	} while (row_masked(im, bottom_y, x0, x0 + rw));
	rh = kept_h - y0;
	int left = 0;
	while (left < rw && col_masked(im, x0 + left, y0, y0 + rh))
		left++;
	left -= left % 8;
	x0 += left;
	int right_x = (rw - left) + x0;
	int kept_w;
	do {
		kept_w = right_x;
		right_x = kept_w - 1;
		if (right_x <= x0)
			break;
	} while (col_masked(im, right_x, y0, y0 + rh));
	rw = kept_w - x0;
	*x = x0;
	*y = y0;
	*w = rw;
	*h = rh;
}

static int pack_cell(const Image *im, int x, int y, int w, int h, int origin_w, int origin_h, Buf *cell)
{
	if (w < 0)
		w = 0;
	if (h < 0)
		h = 0;
	int stride = (w + 7) >> 3;
	Buf bits, mask;
	buf_init(&bits);
	buf_init(&mask);
	int emit_mask = 0;
	if (im->has_mask) {
		const uint8_t *mp = im->px + (size_t)im->w * im->h;
		for (int yy = y; yy < y + h && !emit_mask; yy++) {
			for (int xx = x; xx < x + w; xx++) {
				if ((int8_t)mp[(size_t)yy * im->w + xx] >= 0) {
					emit_mask = 1;
					break;
				}
			}
		}
	}
	for (int yy = y; yy < y + h; yy++) {
		unsigned acc = 0, macc = 0;
		int nb = 0, mb = 0;
		for (int xx = x; xx < x + w; xx++) {
			int transparent = 0;
			if (emit_mask) {
				uint8_t mv = im->px[(size_t)im->w * im->h + (size_t)yy * im->w + xx];
				if ((int8_t)mv >= 0)
					transparent = 1;
			}
			if (((int8_t)im->px[(size_t)yy * im->w + xx] < 0) && !transparent)
				acc |= 1u << (7 - nb);
			nb++;
			if (nb == 8) {
				buf_add_byte(&bits, (uint8_t)acc);
				acc = 0;
				nb = 0;
			}
			if (emit_mask) {
				if (!transparent)
					macc |= 1u << (7 - mb);
				mb++;
				if (mb == 8) {
					buf_add_byte(&mask, (uint8_t)macc);
					macc = 0;
					mb = 0;
				}
			}
		}
		if (nb > 0)
			buf_add_byte(&bits, (uint8_t)acc);
		if (emit_mask && mb > 0)
			buf_add_byte(&mask, (uint8_t)macc);
	}
	int planes = emit_mask ? 2 : 1;
	static const uint8_t padtab[4] = { 0, 3, 2, 1 };
	int raw = stride * h * planes + padtab[stride & 3];
	int alloc = raw < 0x11 ? 0x20 : raw + 0x10;
	uint8_t *block = calloc((size_t)alloc, 1);
	if (!block) {
		buf_free(&bits);
		buf_free(&mask);
		return -1;
	}
	uint16_t *hd = (uint16_t *)block;
	hd[0] = (uint16_t)w;
	hd[1] = (uint16_t)h;
	hd[2] = (uint16_t)stride;
	hd[3] = (uint16_t)(x);		     /* left */
	hd[4] = (uint16_t)((origin_w) - (x + w)); /* right */
	hd[5] = (uint16_t)(y);		     /* top */
	hd[6] = (uint16_t)((origin_h) - (y + h)); /* bottom */
	uint8_t flags = 4;
	if (emit_mask)
		flags = (uint8_t)((flags & ~3) | 1 | 2);
	block[14] = flags;
	if (bits.len)
		memcpy(block + 16, bits.data, bits.len);
	if (emit_mask && mask.len)
		memcpy(block + 16 + (size_t)stride * h, mask.data, mask.len);
	buf_add(cell, block, (size_t)alloc);
	while (cell->len < 0x20)
		buf_add_byte(cell, 0);
	free(block);
	buf_free(&bits);
	buf_free(&mask);
	return 0;
}

int image_compile_cell(const Image *im, int frame, int cell_w, int cell_h,
		       Buf *cell, int *full_w, int *full_h)
{
	int x = 0, y = 0, w = im->w, h = im->h;
	if (cell_w > 0 && cell_h > 0) {
		x = frame * cell_w;
		w = cell_w;
		h = cell_h;
		if (x + w > im->w)
			return -1;
	}
	int ox = x, oy = y, ow = w, oh = h;
	optimize_rect(im, &x, &y, &w, &h);
	/* margins are relative to the cell, not the whole sheet */
	int rel_x = x - ox, rel_y = y - oy;
	if (pack_cell(im, x, y, w, h, ow, oh, cell))
		return -1;
	/* pack_cell stored left/top relative to the image origin of the
	 * rectangle it was given via origin_w/h = ow/oh and x,y absolute.
	 * Recompute header margins from the cell origin. */
	if (cell->len >= 16) {
		uint16_t *hd = (uint16_t *)cell->data;
		hd[3] = (uint16_t)rel_x;
		hd[4] = (uint16_t)(ow - (rel_x + w));
		hd[5] = (uint16_t)rel_y;
		hd[6] = (uint16_t)(oh - (rel_y + h));
	}
	if (full_w)
		*full_w = (cell_w > 0) ? cell_w : im->w;
	if (full_h)
		*full_h = (cell_h > 0) ? cell_h : im->h;
	(void)frame;
	return 0;
}

static int write_playdate_image(const char *ident4, Buf *payload, int w, int h,
				const char *path, int compress, int is_audio,
				char *err, size_t errlen)
{
	Buf file;
	buf_init(&file);
	buf_add(&file, "Playdate", 8);
	buf_add(&file, ident4, 4);
	uint32_t flags = 0;
	size_t raw_len = payload->len;
	if (compress && !is_audio) {
		flags |= 0x80000000u;
		if (buf_compress(payload, 9, err, errlen)) {
			buf_free(&file);
			return -1;
		}
	}
	buf_add_u32(&file, flags);
	if (compress && !is_audio) {
		buf_add_u32(&file, (uint32_t)raw_len);
		if (!is_audio) {
			buf_add_u32(&file, (uint32_t)w);
			buf_add_u32(&file, (uint32_t)h);
			buf_add_u32(&file, 0);
		}
	}
	buf_add(&file, payload->data, payload->len);
	int rc = buf_write(&file, path, err, errlen);
	buf_free(&file);
	return rc;
}

int image_write_pdi(const Image *im, const char *path, int compress,
		    char *err, size_t errlen)
{
	Buf cell;
	buf_init(&cell);
	int w = 0, h = 0;
	if (image_compile_cell(im, 0, 0, 0, &cell, &w, &h)) {
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	int rc = write_playdate_image(" IMG", &cell, w, h, path, compress, 0, err, errlen);
	buf_free(&cell);
	return rc;
}

int image_write_pdt(const Image *im, int cell_w, int cell_h, const char *path,
		    int compress, char *err, size_t errlen)
{
	if (cell_w <= 0 || cell_h <= 0 || im->w % cell_w || im->h % cell_h) {
		snprintf(err, errlen, "%s: image size %ix%i isn't a multiple of the cell size, %ix%i",
			 path, im->w, im->h, cell_w, cell_h);
		return -1;
	}
	int n = (im->w / cell_w) * (im->h / cell_h);
	if (n >= 32768) {
		snprintf(err, errlen, "Image table is too big, must have fewer than 32,768 images");
		return -1;
	}
	Buf all;
	buf_init(&all);
	buf_add_u16(&all, (uint16_t)n);
	buf_add_u16(&all, (uint16_t)(im->w / cell_w));
	size_t slot = all.len;
	for (int i = 0; i < n; i++)
		buf_add_u32(&all, 0);
	uint32_t acc = 0;
	int cols = im->w / cell_w;
	for (int i = 0; i < n; i++) {
		int col = i % cols;
		int row = i / cols;
		Buf cell;
		buf_init(&cell);
		int x = col * cell_w, y = row * cell_h, w = cell_w, h = cell_h;
		int ox = x, oy = y;
		optimize_rect(im, &x, &y, &w, &h);
		if (pack_cell(im, x, y, w, h, cell_w, cell_h, &cell)) {
			buf_free(&cell);
			buf_free(&all);
			return -1;
		}
		if (cell.len >= 16) {
			uint16_t *hd = (uint16_t *)cell.data;
			hd[3] = (uint16_t)(x - ox);
			hd[4] = (uint16_t)(cell_w - ((x - ox) + w));
			hd[5] = (uint16_t)(y - oy);
			hd[6] = (uint16_t)(cell_h - ((y - oy) + h));
		}
		while (cell.len & 3)
			buf_add_byte(&cell, 0);
		buf_add(&all, cell.data, cell.len);
		acc += (uint32_t)cell.len;
		all.data[slot] = (uint8_t)acc;
		all.data[slot + 1] = (uint8_t)(acc >> 8);
		all.data[slot + 2] = (uint8_t)(acc >> 16);
		all.data[slot + 3] = (uint8_t)(acc >> 24);
		slot += 4;
		buf_free(&cell);
	}
	int rc = write_playdate_image(" IMT", &all, cell_w, cell_h, path, compress, 0, err, errlen);
	buf_free(&all);
	return rc;
}

static int glyph_cp(const char *s, int *cp)
{
	if (!strcmp(s, "space")) {
		*cp = 32;
		return 0;
	}
	if ((s[0] == 'U' || s[0] == 'u') && s[1] == '+') {
		*cp = (int)strtol(s + 2, NULL, 16);
		return 0;
	}
	if (s[0] && s[1] == 0) {
		*cp = (unsigned char)s[0];
		return 0;
	}
	return -1;
}

int image_write_pft(const Image *im, int cell_w, int cell_h, const char *fnt_path,
		    const char *path, int compress, char *err, size_t errlen)
{
	FILE *f = fopen(fnt_path, "rb");
	if (!f) {
		snprintf(err, errlen, "Couldn't open file: %s", fnt_path);
		return -1;
	}
	int tracking = 0;
	typedef struct { int cp, width; } G;
	G *gs = NULL;
	int ng = 0;
	char line[256];
	while (fgets(line, sizeof line, f)) {
		char *p = line;
		while (*p && isspace((unsigned char)*p))
			p++;
		if (*p == 0 || *p == '\n')
			continue;
		if (p[0] == '-' && p[1] == '-')
			continue;
		if (!strncmp(p, "tracking", 8)) {
			char *eq = strchr(p, '=');
			if (eq)
				tracking = atoi(eq + 1);
			continue;
		}
		char name[64];
		int width = 0;
		if (sscanf(p, "%63s %d", name, &width) < 2)
			continue;
		int cp = 0;
		if (glyph_cp(name, &cp))
			continue;
		gs = realloc(gs, (size_t)(ng + 1) * sizeof *gs);
		gs[ng].cp = cp;
		gs[ng].width = width;
		ng++;
	}
	fclose(f);
	if (ng == 0) {
		snprintf(err, errlen, "%s should either have matching image table png/gif or encoded image data in the file", fnt_path);
		free(gs);
		return -1;
	}
	int cols = im->w / cell_w;
	if (cols <= 0 || cell_h <= 0 || im->h % cell_h) {
		snprintf(err, errlen, "invalid character size (%ix%i)", cell_w, cell_h);
		free(gs);
		return -1;
	}
	int nframes = cols * (im->h / cell_h);
	if (nframes < ng) {
		snprintf(err, errlen, "%s has %i entries, but there are only %i images in the table",
			 fnt_path, ng, nframes);
		free(gs);
		return -1;
	}
	/* One page for the simple ASCII case; group by high byte. */
	Buf pagebits;
	buf_init(&pagebits);
	for (int i = 0; i < 64; i++)
		buf_add_byte(&pagebits, 0);
	Buf pagesizes;
	buf_init(&pagesizes);
	Buf pages;
	buf_init(&pages);
	int start = 0;
	while (start < ng) {
		int pageno = gs[start].cp >> 8;
		int end = start;
		while (end < ng && (gs[end].cp >> 8) == pageno)
			end++;
		uint32_t bits[8] = { 0 };
		Buf glyphs;
		buf_init(&glyphs);
		Buf sizes;
		buf_init(&sizes);
		uint32_t acc = 0;
		for (int i = start; i < end; i++) {
			bits[(gs[i].cp & 0xff) >> 5] |= 1u << (gs[i].cp & 31);
			Buf rec;
			buf_init(&rec);
			buf_add_byte(&rec, (uint8_t)gs[i].width);
			buf_add_byte(&rec, 0);
			buf_add_u16(&rec, 0);
			Buf cell;
			buf_init(&cell);
			int col = i % cols;
			int row = i / cols;
			int x = col * cell_w, y = row * cell_h, w = cell_w, h = cell_h;
			optimize_rect(im, &x, &y, &w, &h);
			if (pack_cell(im, x, y, w, h, cell_w, cell_h, &cell)) {
				buf_free(&cell);
				buf_free(&rec);
				free(gs);
				return -1;
			}
			int relx = x - col * cell_w, rely = y - row * cell_h;
			if (cell.len >= 16) {
				uint16_t *hd = (uint16_t *)cell.data;
				hd[3] = (uint16_t)relx;
				hd[4] = (uint16_t)(cell_w - (relx + w));
				hd[5] = (uint16_t)rely;
				hd[6] = (uint16_t)(cell_h - (rely + h));
			}
			while (cell.len & 3)
				buf_add_byte(&cell, 0);
			buf_add(&rec, cell.data, cell.len);
			buf_free(&cell);
			while (rec.len & 3)
				buf_add_byte(&rec, 0);
			buf_add(&glyphs, rec.data, rec.len);
			acc += (uint32_t)rec.len;
			buf_add_u16(&sizes, (uint16_t)acc);
			buf_free(&rec);
		}
		Buf page;
		buf_init(&page);
		buf_add_byte(&page, 0);
		buf_add_byte(&page, 0);
		buf_add_byte(&page, 0);
		buf_add_byte(&page, (uint8_t)(sizes.len / 2));
		for (int w = 0; w < 8; w++)
			buf_add_u32(&page, bits[w]);
		buf_add(&page, sizes.data, sizes.len);
		while (page.len & 3)
			buf_add_byte(&page, 0);
		buf_add(&page, glyphs.data, glyphs.len);
		buf_add_u32(&pagesizes, (uint32_t)page.len);
		buf_add(&pages, page.data, page.len);
		pagebits.data[pageno >> 3] |= (uint8_t)(1u << (pageno & 7));
		buf_free(&page);
		buf_free(&glyphs);
		buf_free(&sizes);
		start = end;
	}
	Buf payload;
	buf_init(&payload);
	buf_add_byte(&payload, (uint8_t)cell_w);
	buf_add_byte(&payload, (uint8_t)cell_h);
	buf_add_byte(&payload, (uint8_t)tracking);
	buf_add_byte(&payload, 0);
	buf_add(&payload, pagebits.data, pagebits.len);
	buf_add(&payload, pagesizes.data, pagesizes.len);
	buf_add(&payload, pages.data, pages.len);
	int rc = write_playdate_image(" FNT", &payload, cell_w, cell_h, path, compress, 0, err, errlen);
	buf_free(&payload);
	buf_free(&pages);
	buf_free(&pagesizes);
	buf_free(&pagebits);
	free(gs);
	return rc;
}

static int inflate_all(const uint8_t *src, size_t srclen, size_t expect, Buf *out,
		       char *err, size_t errlen)
{
	z_stream z;
	memset(&z, 0, sizeof z);
	if (inflateInit(&z) != Z_OK) {
		snprintf(err, errlen, "inflate init failed");
		return -1;
	}
	buf_reserve(out, expect ? expect : srclen * 4 + 64);
	z.next_in = (Bytef *)src;
	z.avail_in = (uInt)srclen;
	int rc;
	do {
		if (out->len + 4096 > out->cap)
			buf_reserve(out, 4096);
		z.next_out = out->data + out->len;
		z.avail_out = (uInt)(out->cap - out->len);
		rc = inflate(&z, Z_NO_FLUSH);
		out->len = out->cap - z.avail_out;
		if (rc != Z_OK && rc != Z_STREAM_END) {
			inflateEnd(&z);
			snprintf(err, errlen, "inflate failed");
			return -1;
		}
	} while (rc != Z_STREAM_END);
	inflateEnd(&z);
	return 0;
}

static void cell_to_rgba(const uint8_t *cell, size_t len, int full_w, int full_h,
			 uint8_t *rgba)
{
	if (len < 16)
		return;
	const uint16_t *hd = (const uint16_t *)cell;
	int cw = hd[0], ch = hd[1], stride = hd[2];
	int left = hd[3], right = hd[4], top = hd[5], bottom = hd[6];
	int flags = hd[7];
	if (full_w <= 0)
		full_w = left + cw + right;
	if (full_h <= 0)
		full_h = top + ch + bottom;
	int mask = flags & 3;
	size_t plane = (size_t)stride * ch;
	const uint8_t *bits = cell + 16;
	const uint8_t *mbits = bits + plane;
	for (int y = 0; y < full_h; y++) {
		for (int x = 0; x < full_w; x++) {
			size_t di = ((size_t)y * full_w + x) * 4;
			int ix = x - left, iy = y - top;
			uint8_t r = 0, a = 255;
			if (ix >= 0 && iy >= 0 && ix < cw && iy < ch &&
			    (size_t)stride * iy + (ix / 8) < (len > 16 ? len - 16 : 0)) {
				int byte = bits[(size_t)iy * stride + ix / 8];
				int bit = (byte >> (7 - (ix & 7))) & 1;
				r = bit ? 255 : 0;
				if (mask && plane + (size_t)iy * stride + ix / 8 + 16 <= len) {
					int mb = mbits[(size_t)iy * stride + ix / 8];
					a = ((mb >> (7 - (ix & 7))) & 1) ? 255 : 0;
				}
			} else if (ix < 0 || iy < 0 || ix >= cw || iy >= ch) {
				a = 0;
				r = 0;
			}
			rgba[di] = rgba[di + 1] = rgba[di + 2] = r;
			rgba[di + 3] = a;
		}
	}
}

int image_read_compiled(const uint8_t *data, size_t len, Decoded *d,
			char *err, size_t errlen)
{
	memset(d, 0, sizeof *d);
	if (len < 16 || memcmp(data, "Playdate", 8) != 0) {
		snprintf(err, errlen, "not a playdate image");
		return -1;
	}
	char kind[5] = { 0 };
	memcpy(kind, data + 8, 4);
	uint32_t flags = (uint32_t)data[12] | ((uint32_t)data[13] << 8) |
			 ((uint32_t)data[14] << 16) | ((uint32_t)data[15] << 24);
	size_t off = 16;
	int compressed = (flags & 0x80000000u) != 0;
	Buf raw;
	buf_init(&raw);
	int full_w = 0, full_h = 0;
	if (compressed) {
		if (off + 16 > len) {
			snprintf(err, errlen, "truncated image");
			return -1;
		}
		uint32_t uncomp = (uint32_t)data[off] | ((uint32_t)data[off + 1] << 8) |
				  ((uint32_t)data[off + 2] << 16) | ((uint32_t)data[off + 3] << 24);
		full_w = (int)((uint32_t)data[off + 4] | ((uint32_t)data[off + 5] << 8) |
			       ((uint32_t)data[off + 6] << 16) | ((uint32_t)data[off + 7] << 24));
		full_h = (int)((uint32_t)data[off + 8] | ((uint32_t)data[off + 9] << 8) |
			       ((uint32_t)data[off + 10] << 16) | ((uint32_t)data[off + 11] << 24));
		off += 16;
		if (inflate_all(data + off, len - off, uncomp, &raw, err, errlen))
			return -1;
	} else {
		buf_add(&raw, data + off, len - off);
	}
	int table = strcmp(kind, " IMT") == 0;
	const uint8_t *payload = raw.data;
	size_t plen = raw.len;
	int nframes = 1;
	size_t cursor = 0;
	if (table) {
		if (plen < 4) {
			buf_free(&raw);
			snprintf(err, errlen, "truncated image table");
			return -1;
		}
		nframes = (int)((uint32_t)payload[0] | ((uint32_t)payload[1] << 8) |
				((uint32_t)payload[2] << 16) | ((uint32_t)payload[3] << 24));
		cursor = 4;
	}
	if (nframes < 1)
		nframes = 1;
	/* Measure first cell to learn frame size. */
	if (cursor + 16 > plen) {
		buf_free(&raw);
		snprintf(err, errlen, "truncated cell");
		return -1;
	}
	const uint16_t *hd = (const uint16_t *)(payload + cursor);
	int fw = full_w > 0 ? full_w : (int)hd[3] + hd[0] + hd[4];
	int fh = full_h > 0 ? full_h : (int)hd[5] + hd[1] + hd[6];
	if (fw <= 0 || fh <= 0) {
		buf_free(&raw);
		snprintf(err, errlen, "bad cell size");
		return -1;
	}
	d->cell_w = fw;
	d->cell_h = fh;
	d->nframes = nframes;
	d->w = fw * (table ? nframes : 1);
	d->h = fh;
	d->rgba = calloc((size_t)d->w * d->h * 4, 1);
	if (!d->rgba) {
		buf_free(&raw);
		return -1;
	}
	for (int f = 0; f < nframes; f++) {
		if (cursor + 16 > plen)
			break;
		const uint16_t *ch = (const uint16_t *)(payload + cursor);
		int stride = ch[2];
		int chh = ch[1];
		int planes = (ch[7] & 3) ? 2 : 1;
		size_t cell_bytes = 16 + (size_t)stride * chh * planes;
		/* allocation may be larger (pad + minimum 32). Use the
		 * recorded size when it fits, otherwise the tight size. */
		if (f + 1 == nframes)
			cell_bytes = plen - cursor;
		else if (cursor + cell_bytes + 16 <= plen) {
			/* keep tight size; pad bytes are inside the allocation.
			 * Prefer the alloc size: tight plane plus pad, at least 32. */
			int rawsz = stride * chh * planes + (int)((4 - (stride & 3)) & 3);
			int alloc = rawsz < 0x11 ? 0x20 : rawsz + 0x10;
			if (cursor + (size_t)alloc <= plen)
				cell_bytes = (size_t)alloc;
		}
		uint8_t *dst = d->rgba + (size_t)f * fw * fh * 4;
		/* paint into a frame-sized buffer then blit */
		uint8_t *frame = calloc((size_t)fw * fh * 4, 1);
		if (!frame) {
			buf_free(&raw);
			return -1;
		}
		cell_to_rgba(payload + cursor, cell_bytes, fw, fh, frame);
		memcpy(dst, frame, (size_t)fw * fh * 4);
		free(frame);
		cursor += cell_bytes;
	}
	buf_free(&raw);
	return 0;
}

int decoded_write_png(const Decoded *d, const char *path, char *err, size_t errlen)
{
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		snprintf(err, errlen, "Couldn't write to file at %s, errno=%i", path, 0);
		return -1;
	}
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL;
	if (!png || !info) {
		fclose(fp);
		snprintf(err, errlen, "png write failed");
		return -1;
	}
	if (setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		fclose(fp);
		snprintf(err, errlen, "png write failed");
		return -1;
	}
	png_init_io(png, fp);
	png_set_IHDR(png, info, (png_uint_32)d->w, (png_uint_32)d->h, 8,
		     PNG_COLOR_TYPE_RGB_ALPHA, PNG_INTERLACE_NONE,
		     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	for (int y = 0; y < d->h; y++)
		png_write_row(png, d->rgba + (size_t)y * d->w * 4);
	png_write_end(png, info);
	png_destroy_write_struct(&png, &info);
	fclose(fp);
	return 0;
}
