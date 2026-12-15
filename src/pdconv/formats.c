// Copyright (C) 2026 open-playdate-sdk contributors
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#include "formats.h"
#include "buf.h"
#include "image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static uint16_t ru16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t ru32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int inflate_exact(const uint8_t *src, size_t n, uint8_t *dst, size_t dstlen)
{
	z_stream z;
	memset(&z, 0, sizeof z);
	if (inflateInit(&z) != Z_OK)
		return -1;
	z.next_in = (Bytef *)src;
	z.avail_in = (uInt)n;
	z.next_out = dst;
	z.avail_out = (uInt)dstlen;
	int rc = inflate(&z, Z_FINISH);
	uLong produced = z.total_out;
	inflateEnd(&z);
	return (rc == Z_STREAM_END && produced == dstlen) ? 0 : -1;
}

static void bits_to_rgba(const uint8_t *bits, int w, int h, uint8_t *rgba)
{
	int stride = (w + 7) >> 3;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			int bit = (bits[y * stride + (x >> 3)] >> (7 - (x & 7))) & 1;
			uint8_t v = bit ? 255 : 0;
			size_t i = ((size_t)y * w + x) * 4;
			rgba[i] = rgba[i + 1] = rgba[i + 2] = v;
			rgba[i + 3] = 255;
		}
	}
}

int pdv_export(const uint8_t *data, size_t len, const char *outdir, char *err, size_t errlen)
{
	if (len < 28 || memcmp(data, "Playdate VID", 12) != 0) {
		snprintf(err, errlen, "not a Playdate video");
		return -1;
	}
	int frames = ru16(data + 16);
	float fps;
	memcpy(&fps, data + 20, 4);
	int w = ru16(data + 24);
	int h = ru16(data + 26);
	if (frames <= 0 || w <= 0 || h <= 0 || w > 1024 || h > 1024) {
		snprintf(err, errlen, "bad video header");
		return -1;
	}
	size_t table = 28;
	size_t data_off = table + (size_t)(frames + 1) * 4;
	if (data_off > len) {
		snprintf(err, errlen, "truncated video table");
		return -1;
	}
	int stride = (w + 7) >> 3;
	size_t fb = (size_t)stride * h;
	uint8_t *cur = calloc(fb, 1);
	uint8_t *prev = calloc(fb, 1);
	uint8_t *rgba = malloc(fb * 8 * 4);
	if (!cur || !prev || !rgba) {
		free(cur);
		free(prev);
		free(rgba);
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	char info[256];
	snprintf(info, sizeof info, "%s/video.txt", outdir);
	FILE *meta = fopen(info, "w");
	if (!meta) {
		snprintf(err, errlen, "could not write %s", info);
		goto fail;
	}
	fprintf(meta, "frames=%d\nfps=%g\nwidth=%d\nheight=%d\n", frames, fps, w, h);
	fclose(meta);

	for (int i = 0; i < frames; i++) {
		uint32_t a = ru32(data + table + (size_t)i * 4);
		uint32_t b = ru32(data + table + (size_t)(i + 1) * 4);
		int type = a & 3;
		size_t start = data_off + (a >> 2);
		size_t end = data_off + (b >> 2);
		if (type == 0 || end < start || end > len) {
			snprintf(err, errlen, "bad frame %d", i);
			goto fail;
		}
		const uint8_t *blob = data + start;
		size_t blen = end - start;
		uint8_t *plane = calloc(fb, 1);
		if (!plane) {
			snprintf(err, errlen, "out of memory");
			goto fail;
		}
		if (type == 3 && blen >= 2) {
			uint16_t ilen = ru16(blob);
			if ((size_t)ilen + 2 <= blen &&
			    inflate_exact(blob + 2, ilen, plane, fb) == 0) {
				memcpy(cur, plane, fb);
			} else if (inflate_exact(blob, blen, plane, fb) == 0) {
				memcpy(cur, plane, fb);
			} else {
				free(plane);
				snprintf(err, errlen, "could not decode frame %d", i);
				goto fail;
			}
		} else if (inflate_exact(blob, blen, plane, fb) != 0) {
			free(plane);
			snprintf(err, errlen, "could not decode frame %d", i);
			goto fail;
		} else if (type == 1) {
			memcpy(cur, plane, fb);
		} else {
			for (size_t k = 0; k < fb; k++)
				cur[k] = plane[k] ^ prev[k];
		}
		free(plane);
		memcpy(prev, cur, fb);
		bits_to_rgba(cur, w, h, rgba);
		Decoded d = { .w = w, .h = h, .cell_w = w, .cell_h = h, .nframes = 1, .rgba = rgba };
		char path[1024];
		snprintf(path, sizeof path, "%s/frame-%04d.png", outdir, i);
		if (decoded_write_png(&d, path, err, errlen))
			goto fail;
	}
	free(cur);
	free(prev);
	free(rgba);
	return 0;
fail:
	free(cur);
	free(prev);
	free(rgba);
	return -1;
}

static int unwrap_fnt(const uint8_t *data, size_t len, Buf *raw, int *file_w, int *file_h,
		      char *err, size_t errlen)
{
	if (len < 16 || memcmp(data, "Playdate FNT", 12) != 0) {
		snprintf(err, errlen, "not a Playdate font");
		return -1;
	}
	uint32_t flags = ru32(data + 12);
	if (flags & 0x80000000u) {
		if (len < 36) {
			snprintf(err, errlen, "truncated font");
			return -1;
		}
		*file_w = (int)ru32(data + 20);
		*file_h = (int)ru32(data + 24);
		z_stream z;
		memset(&z, 0, sizeof z);
		if (inflateInit(&z) != Z_OK)
			return -1;
		z.next_in = (Bytef *)(data + 32);
		z.avail_in = (uInt)(len - 32);
		int rc;
		do {
			buf_reserve(raw, 4096);
			z.next_out = raw->data + raw->len;
			z.avail_out = (uInt)(raw->cap - raw->len);
			rc = inflate(&z, Z_NO_FLUSH);
			raw->len = raw->cap - z.avail_out;
			if (rc != Z_OK && rc != Z_STREAM_END) {
				inflateEnd(&z);
				snprintf(err, errlen, "font inflate failed");
				return -1;
			}
		} while (rc != Z_STREAM_END);
		inflateEnd(&z);
	} else {
		buf_add(raw, data + 16, len - 16);
		*file_w = 0;
		*file_h = 0;
	}
	return 0;
}

static void paint_cell(const uint8_t *cell, size_t n, uint8_t *rgba, int canvas_w, int ox, int oy, int sheet_w)
{
	if (n < 16)
		return;
	int cw = ru16(cell);
	int ch = ru16(cell + 2);
	int stride = ru16(cell + 4);
	int left = ru16(cell + 6);
	int top = ru16(cell + 10);
	int flags = ru16(cell + 14);
	const uint8_t *bits = cell + 16;
	const uint8_t *mask = bits + (size_t)stride * ch;
	int has_mask = flags & 3;
	for (int y = 0; y < ch; y++) {
		for (int x = 0; x < cw; x++) {
			size_t bi = (size_t)y * stride + (x >> 3);
			if (16 + bi >= n)
				return;
			int bit = (bits[bi] >> (7 - (x & 7))) & 1;
			int opaque = 1;
			if (has_mask && 16 + (size_t)stride * ch + bi < n)
				opaque = (mask[bi] >> (7 - (x & 7))) & 1;
			int dx = ox + left + x;
			int dy = oy + top + y;
			if (dx < 0 || dy < 0 || dx >= sheet_w)
				continue;
			size_t di = ((size_t)dy * sheet_w + dx) * 4;
			uint8_t v = bit ? 255 : 0;
			rgba[di] = rgba[di + 1] = rgba[di + 2] = v;
			rgba[di + 3] = opaque ? 255 : 0;
		}
	}
	(void)canvas_w;
}

int pft_export(const uint8_t *data, size_t len, const char *stem, char *err, size_t errlen)
{
	Buf raw;
	buf_init(&raw);
	int file_w = 0, file_h = 0;
	if (unwrap_fnt(data, len, &raw, &file_w, &file_h, err, errlen))
		return -1;
	if (raw.len < 8) {
		snprintf(err, errlen, "truncated font");
		buf_free(&raw);
		return -1;
	}
	int cell_w = raw.data[0];
	int cell_h = raw.data[1];
	int tracking = raw.data[2];
	size_t map_bytes = 64;
	if (raw.len > 4 + 128) {
		/* Pages above 511 use a 128-byte map. A 64-byte map is followed
		 * by a page-size word; if that word is larger than the rest of
		 * the file, the map is the long one. */
		uint32_t sz = ru32(raw.data + 4 + 64);
		if (sz == 0 || 4 + 64 + 4 + sz > raw.len)
			map_bytes = 128;
	}
	if (4 + map_bytes + 4 > raw.len) {
		snprintf(err, errlen, "truncated font page map");
		buf_free(&raw);
		return -1;
	}
	char textpath[1024], pngpath[1024];
	snprintf(textpath, sizeof textpath, "%s.fnt", stem);
	snprintf(pngpath, sizeof pngpath, "%s.png", stem);
	FILE *tf = fopen(textpath, "w");
	if (!tf) {
		snprintf(err, errlen, "could not write %s", textpath);
		buf_free(&raw);
		return -1;
	}
	fprintf(tf, "tracking=%d\n", tracking);
	if (file_w)
		fprintf(tf, "width=%d\nheight=%d\n", file_w, file_h);

	int pages[1024];
	int npages = 0;
	for (int i = 0; i < (int)map_bytes * 8 && npages < 1024; i++) {
		if (raw.data[4 + i / 8] & (1u << (i & 7)))
			pages[npages++] = i;
	}
	size_t off = 4 + map_bytes;
	/* Collect glyph cells to paint after we know the count. */
	typedef struct { int cp, adv, gw, gh; uint8_t *cell; size_t n; } Glyph;
	Glyph *gs = NULL;
	int ng = 0;
	for (int p = 0; p < npages; p++) {
		if (off + 4 > raw.len)
			break;
		uint32_t pagesz = ru32(raw.data + off);
		off += 4;
		if (off + pagesz > raw.len)
			break;
		const uint8_t *page = raw.data + off;
		int count = page[3];
		size_t hdr = 4 + 32;
		if (hdr + (size_t)count * 2 > pagesz)
			break;
		size_t size_at = hdr;
		while ((size_at + (size_t)count * 2) & 3)
			size_at++;
		/* size table starts at byte 36; pad may follow it */
		size_t sizes = 36;
		size_t glyph_at = sizes + (size_t)count * 2;
		if (glyph_at & 3)
			glyph_at = (glyph_at + 3) & ~(size_t)3;
		uint32_t prev = 0;
		for (int g = 0; g < count; g++) {
			uint32_t end = ru16(page + sizes + (size_t)g * 2);
			if (end < prev || glyph_at + end > pagesz)
				break;
			const uint8_t *blob = page + glyph_at + prev;
			size_t blen = end - prev;
			int cp = -1;
			/* Which codepoint this slot is: walk the page bitset. */
			int seen = 0;
			for (int bit = 0; bit < 256; bit++) {
				uint32_t word = ru32(page + 4 + (bit >> 5) * 4);
				if (word & (1u << (bit & 31))) {
					if (seen == g) {
						cp = (pages[p] << 8) | bit;
						break;
					}
					seen++;
				}
			}
			if (cp >= 0 && blen >= 4) {
				int adv = blob[0];
				int sn = blob[1];
				int ln = ru16(blob + 2);
				size_t c = 4 + (size_t)sn * 2;
				if (c & 3)
					c = (c + 3) & ~(size_t)3;
				c += (size_t)ln * 4;
				if (c + 16 <= blen) {
					gs = realloc(gs, (size_t)(ng + 1) * sizeof *gs);
					gs[ng].cp = cp;
					gs[ng].adv = adv;
					gs[ng].gw = ru16(blob + c);
					gs[ng].gh = ru16(blob + c + 2);
					int left = ru16(blob + c + 6);
					int right = ru16(blob + c + 8);
					int top = ru16(blob + c + 10);
					int bot = ru16(blob + c + 12);
					gs[ng].gw = left + gs[ng].gw + right;
					gs[ng].gh = top + gs[ng].gh + bot;
					if (gs[ng].gw <= 0)
						gs[ng].gw = cell_w > 0 ? cell_w : 8;
					if (gs[ng].gh <= 0)
						gs[ng].gh = cell_h > 0 ? cell_h : 8;
					gs[ng].n = blen - c;
					gs[ng].cell = malloc(gs[ng].n);
					memcpy(gs[ng].cell, blob + c, gs[ng].n);
					ng++;
					if (cp == 32)
						fprintf(tf, "space\t%d\n", adv);
					else if (cp >= 33 && cp < 127 && cp != '\t')
						fprintf(tf, "%c\t%d\n", cp, adv);
					else
						fprintf(tf, "U+%04X\t%d\n", cp, adv);
				}
			}
			prev = end;
		}
		off += pagesz;
		(void)size_at;
	}
	fclose(tf);

	int sheet_h = 1, sheet_w = 0;
	for (int i = 0; i < ng; i++) {
		if (gs[i].gh > sheet_h)
			sheet_h = gs[i].gh;
		sheet_w += gs[i].gw > 0 ? gs[i].gw : 1;
	}
	if (ng == 0 || sheet_w <= 0) {
		snprintf(err, errlen, "font has no glyphs");
		buf_free(&raw);
		return -1;
	}
	uint8_t *rgba = calloc((size_t)sheet_w * sheet_h * 4, 1);
	int x = 0;
	for (int i = 0; i < ng; i++) {
		paint_cell(gs[i].cell, gs[i].n, rgba, gs[i].gw, x, 0, sheet_w);
		x += gs[i].gw;
		free(gs[i].cell);
	}
	free(gs);
	Decoded d = { .w = sheet_w, .h = sheet_h, .rgba = rgba };
	int rc = decoded_write_png(&d, pngpath, err, errlen);
	free(rgba);
	buf_free(&raw);
	return rc;
}

static int rle_run(const uint8_t *data, size_t len, size_t *p, int *count, int *bitwidth,
		  int *nbits, uint32_t *acc)
{
	if (*count == 0) {
		if (*acc != 0 || *p + 1 >= len)
			return 0;
		uint8_t b0 = data[(*p)++];
		uint8_t b1 = data[(*p)++];
		*bitwidth = b0 >> 3;
		*count = (((b0 & 7) << 8) | b1) + 1;
		*nbits = 0;
	}
	while (*p < len && *nbits < *bitwidth) {
		*acc = (*acc << 8) | data[(*p)++];
		*nbits += 8;
	}
	if (*nbits < *bitwidth)
		return 0;
	int leftover = *nbits - *bitwidth;
	(*count)--;
	*nbits = leftover;
	uint32_t val = *acc >> (leftover & 31);
	*acc = leftover < 32 ? (*acc & ((1u << leftover) - 1u)) : 0;
	return (int)val + 1;
}

int rle_export(const uint8_t *data, size_t len, const char *pngpath, char *err, size_t errlen)
{
	const int w = 400, h = 240, pixels = w * h;
	if (len < 3) {
		snprintf(err, errlen, "truncated rle");
		return -1;
	}
	int color = data[0] != 0;
	size_t p = 1;
	int count = 0, bitwidth = 0, nbits = 0;
	uint32_t acc = 0;
	uint8_t *bits = calloc((size_t)pixels / 8, 1);
	if (!bits) {
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	int i = 0;
	while (i < pixels) {
		int run = rle_run(data, len, &p, &count, &bitwidth, &nbits, &acc);
		if (run <= 0) {
			run = pixels - i;
		}
		if (i + run > pixels)
			run = pixels - i;
		if (color) {
			for (int k = 0; k < run; k++) {
				int px = i + k;
				bits[px >> 3] |= (uint8_t)(0x80 >> (px & 7));
			}
		}
		i += run;
		color ^= 1;
	}
	uint8_t *rgba = malloc((size_t)pixels * 4);
	if (!rgba) {
		free(bits);
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	for (int px = 0; px < pixels; px++) {
		uint8_t v = (bits[px >> 3] & (uint8_t)(0x80 >> (px & 7))) ? 255 : 0;
		rgba[px * 4] = rgba[px * 4 + 1] = rgba[px * 4 + 2] = v;
		rgba[px * 4 + 3] = 255;
	}
	free(bits);
	Decoded d = { .w = w, .h = h, .rgba = rgba };
	int rc = decoded_write_png(&d, pngpath, err, errlen);
	free(rgba);
	return rc;
}

int pdos_list(const uint8_t *data, size_t len, const char *outpath, char *err, size_t errlen)
{
	if (len < 30 || memcmp(data, "PK\x03\x04", 4) != 0) {
		snprintf(err, errlen, "not a Playdate OS zip");
		return -1;
	}
	FILE *f = fopen(outpath, "w");
	if (!f) {
		snprintf(err, errlen, "could not write %s", outpath);
		return -1;
	}
	fprintf(f, "Playdate OS bundle\n");
	size_t off = 0;
	int n = 0;
	while (off + 30 <= len && memcmp(data + off, "PK\x03\x04", 4) == 0) {
		uint16_t flags = ru16(data + off + 6);
		uint32_t csize = ru32(data + off + 18);
		uint32_t usize = ru32(data + off + 22);
		uint16_t nlen = ru16(data + off + 26);
		uint16_t elen = ru16(data + off + 28);
		if (off + 30 + nlen > len)
			break;
		fprintf(f, "%.*s  %u bytes%s\n", nlen, (const char *)data + off + 30,
			usize, (flags & 1) ? "  encrypted" : "");
		off += 30 + nlen + elen + csize;
		n++;
	}
	fprintf(f, "%d entries\n", n);
	fclose(f);
	return n > 0 ? 0 : -1;
}
