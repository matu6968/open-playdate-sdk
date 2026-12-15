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

#include "assets.h"
#include "buf.h"
#include "formats.h"
#include "image.h"

#include <stdio.h>
#include <zlib.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void usage(void)
{
	fprintf(stderr,
		"usage: pdconv <file> [outdir]\n"
		"  .pdz  unpack entries\n"
		"  .pdi/.pdt  write PNG\n"
		"  .pdv  write PNG frames and video.txt\n"
		"  .pft  write a .fnt listing and a glyph sheet PNG\n"
		"  .pds  write strings text\n"
		"  .pda  write WAV\n"
		"  .pdos list the OS bundle (a zip); .pdfw and .pdkey are named only\n"
		"  .rle  write a 400x240 PNG\n");
}

static int ensure(const char *path)
{
	struct stat st;
	if (stat(path, &st) == 0)
		return 0;
	return mkdir(path, 0777);
}

static uint32_t ru32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static const char *ext_for(int type)
{
	switch (type & 0x7f) {
	case 1: return "luac";
	case 2: return "pdi";
	case 3: return "pdt";
	case 4: return "pdv";
	case 5: return "pda";
	case 6: return "pds";
	case 7: return "pft";
	case 8: return "pft";
	default: return "bin";
	}
}

static int unpack_pdz(const uint8_t *data, size_t len, const char *outdir)
{
	if (len < 16 || memcmp(data, "Playdate PDZ", 12) != 0) {
		fprintf(stderr, "error: not a pdz\n");
		return 1;
	}
	uint32_t flags = ru32(data + 12);
	if (flags & 0x40000000u) {
		fprintf(stderr, "error: encrypted pdz (flag 0x40000000) left untouched\n");
		return 1;
	}
	ensure(outdir);
	size_t off = 16;
	int n = 0;
	while (off + 4 <= len) {
		uint32_t head = ru32(data + off);
		int type = head & 0xff;
		uint32_t elen = head >> 8;
		off += 4;
		if (off >= len)
			break;
		size_t ns = off;
		while (ns < len && data[ns])
			ns++;
		if (ns >= len)
			break;
		char name[128];
		size_t namelen = ns - off;
		if (namelen >= sizeof name)
			namelen = sizeof name - 1;
		memcpy(name, data + off, namelen);
		name[namelen] = 0;
		off = (ns + 1 + 3) & ~(size_t)3;
		int compressed = (type & 0x80) != 0;
		int kind = type & 0x7f;
		if (kind == 5 && off + 4 <= len)
			off += 4; /* sample-rate word lives with the entry header */
		const uint8_t *payload = data + off;
		uint32_t plen = elen;
		Buf raw;
		buf_init(&raw);
		if (compressed) {
			if (off + 4 > len)
				break;
			uint32_t rawsz = ru32(data + off);
			off += 4;
			plen = elen - 4;
			if (kind == 5)
				plen -= 4;
			payload = data + off;
			z_stream z;
			memset(&z, 0, sizeof z);
			if (inflateInit(&z) != Z_OK)
				return 1;
			z.next_in = (Bytef *)payload;
			z.avail_in = plen;
			int rc;
			do {
				buf_reserve(&raw, 4096);
				z.next_out = raw.data + raw.len;
				z.avail_out = (uInt)(raw.cap - raw.len);
				rc = inflate(&z, Z_NO_FLUSH);
				raw.len = raw.cap - z.avail_out;
				if (rc != Z_OK && rc != Z_STREAM_END) {
					inflateEnd(&z);
					fprintf(stderr, "error: inflate %s\n", name);
					return 1;
				}
			} while (rc != Z_STREAM_END);
			inflateEnd(&z);
			(void)rawsz;
			off += plen;
		} else {
			if (kind == 5 && plen >= 4)
				plen -= 4;
			buf_add(&raw, payload, plen);
			off += plen;
		}
		char path[1024];
		snprintf(path, sizeof path, "%s/%s.%s", outdir, name, ext_for(kind));
		for (char *s = path + strlen(outdir) + 1; *s; s++) {
			if (*s == '/') {
				*s = 0;
				ensure(path);
				*s = '/';
			}
		}
		char err[256];
		if (buf_write(&raw, path, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			buf_free(&raw);
			return 1;
		}
		if (kind == 1) {
			snprintf(path, sizeof path, "%s/%s.luac", outdir, name);
			/* already written as .luac via ext_for */
		}
		printf("%s.%s\n", name, ext_for(kind));
		buf_free(&raw);
		n++;
		(void)n;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		usage();
		return 1;
	}
	const char *path = argv[1];
	const char *outdir = argc > 2 ? argv[2] : ".";
	Buf file;
	char err[512];
	if (buf_read_file(&file, path, err, sizeof err)) {
		fprintf(stderr, "error: %s\n", err);
		return 1;
	}
	const char *dot = strrchr(path, '.');
	if (dot && !strcmp(dot, ".pdz"))
		return unpack_pdz(file.data, file.len, outdir);
	if (dot && (!strcmp(dot, ".pdi") || !strcmp(dot, ".pdt"))) {
		Decoded d;
		if (image_read_compiled(file.data, file.len, &d, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		char outp[1024];
		snprintf(outp, sizeof outp, "%s/%s", outdir, path);
		/* replace extension */
		char *base = strrchr(path, '/');
		base = base ? base + 1 : (char *)path;
		snprintf(outp, sizeof outp, "%s/%s", outdir, base);
		char *e = strrchr(outp, '.');
		if (e)
			strcpy(e, ".png");
		ensure(outdir);
		if (decoded_write_png(&d, outp, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			decoded_free(&d);
			return 1;
		}
		printf("%s\n", outp);
		decoded_free(&d);
		return 0;
	}
	if (dot && !strcmp(dot, ".pds")) {
		Buf text;
		buf_init(&text);
		if (pds_to_text(file.data, file.len, &text, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		char outp[1024];
		const char *base = strrchr(path, '/');
		base = base ? base + 1 : path;
		snprintf(outp, sizeof outp, "%s/%s", outdir, base);
		char *e = strrchr(outp, '.');
		if (e)
			strcpy(e, ".txt");
		ensure(outdir);
		if (buf_write(&text, outp, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		printf("%s\n", outp);
		return 0;
	}
	if (dot && !strcmp(dot, ".pda")) {
		Buf wav;
		buf_init(&wav);
		if (pda_to_wav(file.data, file.len, &wav, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		char outp[1024];
		const char *base = strrchr(path, '/');
		base = base ? base + 1 : path;
		snprintf(outp, sizeof outp, "%s/%s", outdir, base);
		char *e = strrchr(outp, '.');
		if (e)
			strcpy(e, ".wav");
		ensure(outdir);
		if (buf_write(&wav, outp, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		printf("%s\n", outp);
		return 0;
	}
	char outp[1024];
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	if (dot && !strcmp(dot, ".pdv")) {
		snprintf(outp, sizeof outp, "%s/%s", outdir, base);
		char *e = strrchr(outp, '.');
		if (e)
			*e = 0;
		ensure(outdir);
		ensure(outp);
		if (pdv_export(file.data, file.len, outp, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		printf("%s\n", outp);
		return 0;
	}
	if (dot && !strcmp(dot, ".pft")) {
		snprintf(outp, sizeof outp, "%s/%s", outdir, base);
		char *e = strrchr(outp, '.');
		if (e)
			*e = 0;
		ensure(outdir);
		if (pft_export(file.data, file.len, outp, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		printf("%s.fnt\n%s.png\n", outp, outp);
		return 0;
	}
	if (dot && !strcmp(dot, ".pdos")) {
		snprintf(outp, sizeof outp, "%s/%s", outdir, base);
		char *e = strrchr(outp, '.');
		if (e)
			strcpy(e, ".txt");
		ensure(outdir);
		if (pdos_list(file.data, file.len, outp, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		printf("%s\n", outp);
		return 0;
	}
	if (dot && !strcmp(dot, ".rle")) {
		snprintf(outp, sizeof outp, "%s/%s", outdir, base);
		char *e = strrchr(outp, '.');
		if (e)
			strcpy(e, ".png");
		ensure(outdir);
		if (rle_export(file.data, file.len, outp, err, sizeof err)) {
			fprintf(stderr, "error: %s\n", err);
			return 1;
		}
		printf("%s\n", outp);
		return 0;
	}
	if (dot && (!strcmp(dot, ".pdfw") || !strcmp(dot, ".pdkey"))) {
		fprintf(stderr,
			"%s is a device firmware %s. pdconv does not decrypt it.\n",
			base, dot[3] == 'f' ? "image" : "key");
		return 1;
	}
	fprintf(stderr, "error: unsupported file %s\n", path);
	return 1;
}
