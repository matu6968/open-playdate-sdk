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

#define _GNU_SOURCE
#include "assets.h"

#include <ctype.h>
#include <zlib.h>
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int read_quoted(const char **pp, char *dst, size_t dstlen)
{
	const char *p = *pp;
	if (*p != '"')
		return 0;
	p++;
	size_t n = 0;
	for (;;) {
		char c = *p;
		if (c == '\0')
			return 0;
		if (c == '\\') {
			p++;
			c = *p;
			if (c == '\0')
				return 0;
			p++;
			if (c == 'n')
				c = '\n';
			else if (c == 'r')
				c = '\r';
			else if (c == 't')
				c = '\t';
		} else {
			p++;
			if (c == '"')
				c = '\0';
		}
		if (n + 1 >= dstlen)
			return 0;
		dst[n++] = c;
		if (c == '\0')
			break;
	}
	*pp = p;
	return 1;
}

static int kv_cmp(const void *a, const void *b)
{
	const char *const *ka = a;
	const char *const *kb = b;
	return strcmp(ka[0], kb[0]);
}

int compile_strings_file(const char *path, Buf *out, char *err, size_t errlen)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, errlen, "Couldn't open file: %s", path);
		return -1;
	}
	char line[1024];
	char key[1024];
	char val[1024];
	char **pairs = NULL;
	int count = 0;
	while (fgets(line, sizeof line, f)) {
		const char *p = line;
		if (!read_quoted(&p, key, sizeof key))
			continue;
		while (*p && isspace((unsigned char)*p))
			p++;
		if (*p != '=')
			continue;
		p++;
		while (*p && isspace((unsigned char)*p))
			p++;
		if (!read_quoted(&p, val, sizeof val))
			continue;
		pairs = realloc(pairs, (size_t)(count + 1) * 2 * sizeof(char *));
		pairs[count * 2] = strdup(key);
		pairs[count * 2 + 1] = strdup(val);
		count++;
	}
	fclose(f);
	if (count == 0)
		return 0;
	qsort(pairs, (size_t)count, sizeof(char *) * 2, kv_cmp);
	buf_add_u16(out, (uint16_t)count);
	buf_add_u16(out, 0);
	size_t off_at = out->len;
	for (int i = 0; i < count - 1; i++)
		buf_add_u32(out, 0);
	size_t blob = out->len;
	size_t slot = off_at;
	for (int i = 0; i < count; i++) {
		buf_add(out, pairs[i * 2], strlen(pairs[i * 2]) + 1);
		buf_add(out, pairs[i * 2 + 1], strlen(pairs[i * 2 + 1]) + 1);
		if (i < count - 1) {
			uint32_t rel = (uint32_t)(out->len - blob);
			out->data[slot] = (uint8_t)rel;
			out->data[slot + 1] = (uint8_t)(rel >> 8);
			out->data[slot + 2] = (uint8_t)(rel >> 16);
			out->data[slot + 3] = (uint8_t)(rel >> 24);
			slot += 4;
		}
		free(pairs[i * 2]);
		free(pairs[i * 2 + 1]);
	}
	free(pairs);
	return 0;
}

static uint32_t ru32(const uint8_t **p)
{
	const uint8_t *s = *p;
	uint32_t v = ((uint32_t)s[0] << 24) | ((uint32_t)s[1] << 16) |
		     ((uint32_t)s[2] << 8) | s[3];
	*p += 4;
	return v;
}

static uint32_t ru32le(const uint8_t **p)
{
	const uint8_t *s = *p;
	uint32_t v = (uint32_t)s[0] | ((uint32_t)s[1] << 8) |
		     ((uint32_t)s[2] << 16) | ((uint32_t)s[3] << 24);
	*p += 4;
	return v;
}

static uint16_t ru16le(const uint8_t **p)
{
	const uint8_t *s = *p;
	uint16_t v = (uint16_t)(s[0] | (s[1] << 8));
	*p += 2;
	return v;
}

int compile_wav_file(const char *path, Buf *out, uint32_t *rate_and_format,
		     char *err, size_t errlen)
{
	Buf file;
	if (buf_read_file(&file, path, err, errlen))
		return -1;
	const uint8_t *p = file.data;
	const uint8_t *end = file.data + file.len;
	uint32_t bits = 0, rate = 0, channels = 1, fmt = 0xffffffffu, block = 0;
	int fact = 0;
	int saw_data = 0;
	if (p + 12 > end || ru32(&p) != 0x52494646) {
		snprintf(err, errlen, "File doesn't look like a WAV file");
		buf_free(&file);
		return -1;
	}
	(void)ru32le(&p);
	if (ru32(&p) != 0x57415645) {
		snprintf(err, errlen, "File doesn't look like a WAV file");
		buf_free(&file);
		return -1;
	}
	while (p + 8 <= end) {
		uint32_t id = ru32(&p);
		uint32_t sz = ru32le(&p);
		const uint8_t *next = p + sz + (sz & 1);
		if (next > end) {
			snprintf(err, errlen, "Error in WAV file: bad length/truncated file");
			buf_free(&file);
			return -1;
		}
		if (id == 0x666d7420) {
			uint16_t enc = ru16le(&p);
			channels = ru16le(&p);
			rate = ru32le(&p);
			p += 4;
			block = ru16le(&p);
			bits = ru16le(&p);
			if (enc != 1 && enc != 0x11) {
				snprintf(err, errlen, "Unsupported WAV encoding type: %u", enc);
				buf_free(&file);
				return -1;
			}
			if (bits == 8)
				fmt = channels == 1 ? 0 : 1;
			else if (bits == 16 || bits == 24)
				fmt = channels == 1 ? 2 : 3;
			else if (bits == 4 && enc == 0x11)
				fmt = channels == 1 ? 4 : 5;
			else {
				snprintf(err, errlen, "Unexpected sound format");
				buf_free(&file);
				return -1;
			}
		} else if (id == 0x66616374) {
			fact = (int)ru32le(&p);
		} else if (id == 0x64617461) {
			saw_data = 1;
			const uint8_t *s = p;
			if (fmt == 2 || fmt == 3) {
				if (bits == 24) {
					for (uint32_t i = 0; i < sz / 3; i++) {
						buf_add_byte(out, s[1]);
						buf_add_byte(out, s[2]);
						s += 3;
					}
				} else {
					buf_add(out, s, sz);
				}
			} else if (fmt == 0 || fmt == 1) {
				for (uint32_t i = 0; i < sz; i++)
					buf_add_byte(out, (uint8_t)(s[i] + 0x80));
			} else if (fmt == 4 || fmt == 5) {
				buf_add_u16(out, (uint16_t)block);
				const uint8_t *lim = s + sz;
				int left = fact;
				if (fmt == 5 && (long)fact < (long)(end - file.data) / 2)
					left = fact << 1;
				while (s < lim && left > 0) {
					const uint8_t *chunk = s + (int)block;
					if (chunk > lim)
						chunk = lim;
					if (s + 4 > lim)
						break;
					uint32_t pred = ru32le(&s);
					if ((pred >> 16) > 0x58) {
						snprintf(err, errlen, "Bad ADPCM data (idx > 88)");
						buf_free(&file);
						return -1;
					}
					buf_add_u32(out, pred);
					left--;
					if (fmt == 5) {
						if (s + 4 > lim)
							break;
						pred = ru32le(&s);
						if ((pred >> 16) > 0x58) {
							snprintf(err, errlen, "Bad ADPCM data (idx > 88)");
							buf_free(&file);
							return -1;
						}
						buf_add_u32(out, pred);
						left--;
						while (s + 8 <= chunk && left > 0) {
							uint32_t a = ru32le(&s);
							uint32_t b = ru32le(&s);
							uint8_t bytes[8] = {
								(uint8_t)((b & 0xf) | ((a & 0xf) << 4)),
								(uint8_t)(((b >> 4) & 0xf) | (a & 0xf0)),
								(uint8_t)(((b >> 8) & 0xf) | ((a >> 4) & 0xf0)),
								(uint8_t)(((b >> 12) & 0xf) | ((a >> 8) & 0xf0)),
								(uint8_t)(((b >> 16) & 0xf) | ((a >> 12) & 0xf0)),
								(uint8_t)(((b >> 20) & 0xf) | ((a >> 16) & 0xf0)),
								(uint8_t)(((b >> 24) & 0xf) | ((a >> 20) & 0xf0)),
								(uint8_t)(((b >> 28) & 0xf) | ((a >> 24) & 0xf0)),
							};
							for (int k = 0; k < 8 && left > 0; k++) {
								buf_add_byte(out, bytes[k]);
								left--;
							}
						}
					} else {
						while (s < chunk && left > 0) {
							uint8_t b = *s++;
							buf_add_byte(out, (uint8_t)((b >> 4) | (b << 4)));
							left -= 2;
						}
					}
				}
			}
		}
		p = next;
	}
	buf_free(&file);
	if (!saw_data || out->len == 0) {
		snprintf(err, errlen, "Didn't find data in audio file");
		return -1;
	}
	if (rate_and_format)
		*rate_and_format = (fmt << 24) | rate;
	return 0;
}

int write_playdate_file(const char *path, const char *ident4, Buf *payload,
			int w, int h, int compress, int force_raw,
			uint32_t base_flags, char *err, size_t errlen)
{
	Buf file;
	buf_init(&file);
	buf_add(&file, "Playdate", 8);
	buf_add(&file, ident4, 4);
	uint32_t flags = base_flags;
	size_t raw_len = payload->len;
	int do_c = compress && !force_raw;
	if (do_c) {
		flags |= 0x80000000u;
		if (buf_compress(payload, 9, err, errlen)) {
			buf_free(&file);
			return -1;
		}
	}
	buf_add_u32(&file, flags);
	if (do_c) {
		buf_add_u32(&file, (uint32_t)raw_len);
		buf_add_u32(&file, (uint32_t)w);
		buf_add_u32(&file, (uint32_t)h);
		buf_add_u32(&file, 0);
	}
	buf_add(&file, payload->data, payload->len);
	int rc = buf_write(&file, path, err, errlen);
	buf_free(&file);
	return rc;
}

/* ---- ELF -> pdex.bin ---- */

static void md5_region(const uint8_t *p, size_t n, uint8_t out[16]);

int compile_pdex(const char *elf_path, Buf *out, char *err, size_t errlen)
{
	Buf file;
	if (buf_read_file(&file, elf_path, err, errlen))
		return -1;
	if (file.len < sizeof(Elf64_Ehdr) || memcmp(file.data, ELFMAG, SELFMAG) != 0) {
		snprintf(err, errlen, "processElf");
		buf_free(&file);
		return -1;
	}
	int elf64 = file.data[EI_CLASS] == ELFCLASS64;
	Buf segs;
	buf_init(&segs);
	uint64_t entry = 0;
	uint64_t bss_size = 0;
	uint32_t *relocs = NULL;
	size_t nrel = 0;

	if (elf64) {
		const Elf64_Ehdr *eh = (const Elf64_Ehdr *)file.data;
		entry = eh->e_entry;
		if (eh->e_phoff + (uint64_t)eh->e_phnum * eh->e_phentsize > file.len) {
			snprintf(err, errlen, "processElf");
			buf_free(&file);
			return -1;
		}
		for (int i = 0; i < eh->e_phnum; i++) {
			const Elf64_Phdr *ph = (const Elf64_Phdr *)(file.data + eh->e_phoff + (size_t)i * eh->e_phentsize);
			if (ph->p_filesz == 0)
				continue;
			if (ph->p_offset + ph->p_filesz > file.len) {
				snprintf(err, errlen, "processElf");
				goto fail;
			}
			buf_add(&segs, file.data + ph->p_offset, (size_t)ph->p_filesz);
			if (ph->p_memsz > ph->p_filesz)
				bss_size += ph->p_memsz - ph->p_filesz;
		}
		if (eh->e_shoff && eh->e_shnum) {
			const Elf64_Shdr *sh = (const Elf64_Shdr *)(file.data + eh->e_shoff);
			const char *str = NULL;
			if (eh->e_shstrndx < eh->e_shnum)
				str = (const char *)(file.data + sh[eh->e_shstrndx].sh_offset);
			for (int i = 0; i < eh->e_shnum; i++) {
				if (sh[i].sh_type != SHT_REL && sh[i].sh_type != SHT_RELA)
					continue;
				if (!str || sh[i].sh_name >= sh[eh->e_shstrndx].sh_size)
					continue;
				const char *nm = str + sh[i].sh_name;
				int want = strcmp(nm, ".rel.text") == 0 || strcmp(nm, ".rela.text") == 0 ||
					   strcmp(nm, ".rel.data") == 0 || strcmp(nm, ".rela.data") == 0 ||
					   strcmp(nm, ".rel.got") == 0 || strcmp(nm, ".rela.got") == 0 ||
					   strcmp(nm, ".rel.got.plt") == 0 || strcmp(nm, ".rela.got.plt") == 0;
				if (!want)
					continue;
				int ents = (int)(sh[i].sh_size / (sh[i].sh_type == SHT_RELA ? sizeof(Elf64_Rela) : sizeof(Elf64_Rel)));
				const uint8_t *base = file.data + sh[i].sh_offset;
				for (int e = 0; e < ents; e++) {
					uint64_t off = sh[i].sh_type == SHT_RELA
						? ((const Elf64_Rela *)base)[e].r_offset
						: ((const Elf64_Rel *)base)[e].r_offset;
					/* Map vaddr to concatenated image offset via PT_LOAD. */
					size_t img = 0;
					int found = 0;
					size_t cursor = 0;
					for (int s = 0; s < eh->e_phnum; s++) {
						const Elf64_Phdr *ph = (const Elf64_Phdr *)(file.data + eh->e_phoff + (size_t)s * eh->e_phentsize);
						if (ph->p_filesz == 0)
							continue;
						if (off >= ph->p_vaddr && off < ph->p_vaddr + ph->p_filesz) {
							img = cursor + (size_t)(off - ph->p_vaddr);
							found = 1;
							break;
						}
						cursor += (size_t)ph->p_filesz;
					}
					if (!found)
						continue;
					if (img >= segs.len) {
						snprintf(err, errlen, "relocation offset outside of binary image");
						fprintf(stderr, "ERROR: relocation offset outside of binary image\n");
						goto fail;
					}
					relocs = realloc(relocs, (nrel + 1) * sizeof(uint32_t));
					relocs[nrel++] = (uint32_t)img;
				}
			}
		}
	} else {
		const Elf32_Ehdr *eh = (const Elf32_Ehdr *)file.data;
		entry = eh->e_entry;
		for (int i = 0; i < eh->e_phnum; i++) {
			const Elf32_Phdr *ph = (const Elf32_Phdr *)(file.data + eh->e_phoff + (size_t)i * eh->e_phentsize);
			if (ph->p_filesz == 0)
				continue;
			if (ph->p_offset + ph->p_filesz > file.len) {
				snprintf(err, errlen, "processElf");
				goto fail;
			}
			buf_add(&segs, file.data + ph->p_offset, ph->p_filesz);
			if (ph->p_memsz > ph->p_filesz)
				bss_size += ph->p_memsz - ph->p_filesz;
		}
		if (eh->e_shoff && eh->e_shnum) {
			const Elf32_Shdr *sh = (const Elf32_Shdr *)(file.data + eh->e_shoff);
			const char *str = NULL;
			if (eh->e_shstrndx < eh->e_shnum)
				str = (const char *)(file.data + sh[eh->e_shstrndx].sh_offset);
			static const char *want_order[] = {
				".rel.data", ".rela.data", ".rel.text", ".rela.text",
				".rel.got", ".rela.got", ".rel.got.plt", ".rela.got.plt"
			};
			for (size_t w = 0; w < sizeof want_order / sizeof want_order[0]; w++) {
				for (int i = 0; i < eh->e_shnum; i++) {
					if (sh[i].sh_type != SHT_REL && sh[i].sh_type != SHT_RELA)
						continue;
					if (!str)
						continue;
					const char *nm = str + sh[i].sh_name;
					if (strcmp(nm, want_order[w]) != 0)
						continue;
					int is_rela = sh[i].sh_type == SHT_RELA;
					size_t entsz = is_rela ? sizeof(Elf32_Rela) : sizeof(Elf32_Rel);
					int ents = (int)(sh[i].sh_size / entsz);
					const uint8_t *base = file.data + sh[i].sh_offset;
					for (int e = 0; e < ents; e++) {
						uint32_t roff;
						uint32_t info;
						if (is_rela) {
							const Elf32_Rela *r = &((const Elf32_Rela *)base)[e];
							roff = r->r_offset;
							info = r->r_info;
						} else {
							const Elf32_Rel *r = &((const Elf32_Rel *)base)[e];
							roff = r->r_offset;
							info = r->r_info;
						}
						unsigned typ = ELF32_R_TYPE(info);
						/* R_ARM_ABS32. PC-relative Thumb jumps are left in place. */
						if (typ != 2)
							continue;
						size_t img = roff;
						int found = 0;
						size_t cursor = 0;
						for (int s = 0; s < eh->e_phnum; s++) {
							const Elf32_Phdr *ph = (const Elf32_Phdr *)(file.data + eh->e_phoff + (size_t)s * eh->e_phentsize);
							if (ph->p_filesz == 0)
								continue;
							if (roff >= ph->p_vaddr && roff < ph->p_vaddr + ph->p_filesz) {
								img = cursor + (size_t)(roff - ph->p_vaddr);
								found = 1;
								break;
							}
							cursor += ph->p_filesz;
						}
						if (!found || img >= segs.len) {
							snprintf(err, errlen, "relocation offset outside of binary image");
							fprintf(stderr, "ERROR: relocation offset outside of binary image\n");
							goto fail;
						}
						relocs = realloc(relocs, (nrel + 1) * sizeof(uint32_t));
						relocs[nrel++] = (uint32_t)img;
					}
				}
			}
		}
	}
	if (segs.len == 0) {
		fprintf(stderr, "ERROR: No binary segments in ELF.\n");
		snprintf(err, errlen, "processElf");
		goto fail;
	}
	uint8_t digest[16];
	md5_region(segs.data, segs.len, digest);
	buf_add(out, "Playdate PDX", 12);
	buf_add_u32(out, 0);
	buf_add(out, digest, 16);
	buf_add_u32(out, (uint32_t)segs.len);
	buf_add_u32(out, (uint32_t)(segs.len + bss_size));
	buf_add_u32(out, (uint32_t)entry);
	buf_add_u32(out, (uint32_t)nrel);
	for (size_t i = 0; i < nrel; i++)
		buf_add_u32(&segs, relocs[i]);
	free(relocs);
	if (buf_compress(&segs, 9, err, errlen)) {
		buf_free(&file);
		buf_free(out);
		return -1;
	}
	buf_add(out, segs.data, segs.len);
	buf_free(&segs);
	buf_free(&file);
	return 0;
fail:
	free(relocs);
	buf_free(&segs);
	buf_free(&file);
	return -1;
}

/* Compact MD5 (public-domain style, RFC 1321). */
static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static void md5_region(const uint8_t *msg, size_t len, uint8_t out[16])
{
	uint32_t h0 = 0x67452301, h1 = 0xefcdab89, h2 = 0x98badcfe, h3 = 0x10325476;
	static const uint32_t K[64] = {
		0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
		0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
		0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
		0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
		0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
		0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
		0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
		0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
	static const int S[64] = {
		7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
		4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
	size_t newlen = len + 1;
	while (newlen % 64 != 56)
		newlen++;
	uint8_t *buf = calloc(newlen + 8, 1);
	memcpy(buf, msg, len);
	buf[len] = 0x80;
	uint64_t bits = (uint64_t)len * 8;
	memcpy(buf + newlen, &bits, 8);
	for (size_t off = 0; off < newlen + 8; off += 64) {
		uint32_t w[16];
		memcpy(w, buf + off, 64);
		uint32_t a = h0, b = h1, c = h2, d = h3;
		for (int i = 0; i < 64; i++) {
			uint32_t f, g;
			if (i < 16) { f = (b & c) | (~b & d); g = (uint32_t)i; }
			else if (i < 32) { f = (d & b) | (~d & c); g = (uint32_t)((5 * i + 1) % 16); }
			else if (i < 48) { f = b ^ c ^ d; g = (uint32_t)((3 * i + 5) % 16); }
			else { f = c ^ (b | ~d); g = (uint32_t)((7 * i) % 16); }
			uint32_t t = d;
			d = c;
			c = b;
			b = b + rol(a + f + K[i] + w[g], S[i]);
			a = t;
		}
		h0 += a; h1 += b; h2 += c; h3 += d;
	}
	free(buf);
	memcpy(out, &h0, 4);
	memcpy(out + 4, &h1, 4);
	memcpy(out + 8, &h2, 4);
	memcpy(out + 12, &h3, 4);
}

int compile_bdf_file(const char *path, Buf *out, int *gw, int *gh,
		     char *err, size_t errlen)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, errlen, "Couldn't open file: %s", path);
		return -1;
	}
	char line[512];
	int w = 0, h = 0, nchars = 0;
	int in = 0, encoding = -1, bw = 0, bh = 0, bbox_w = 0;
	uint8_t *bitmap = NULL;
	int rows = 0;
	typedef struct { int cp; int dw; uint8_t *bits; int rows; int bw; } Glyph;
	Glyph *gs = NULL;
	int ng = 0;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "FONTBOUNDINGBOX ", 16) == 0)
			sscanf(line + 16, "%d %d", &w, &h);
		else if (strncmp(line, "CHARS ", 6) == 0)
			sscanf(line + 6, "%d", &nchars);
		else if (strncmp(line, "STARTCHAR", 9) == 0) {
			in = 1;
			encoding = -1;
			bw = bh = bbox_w = 0;
			free(bitmap);
			bitmap = NULL;
			rows = 0;
		} else if (in && strncmp(line, "ENCODING ", 9) == 0) {
			sscanf(line + 9, "%d", &encoding);
		} else if (in && strncmp(line, "DWIDTH ", 7) == 0) {
			sscanf(line + 7, "%d", &bbox_w);
		} else if (in && strncmp(line, "BBX ", 4) == 0) {
			sscanf(line + 4, "%d %d", &bw, &bh);
		} else if (in && strncmp(line, "BITMAP", 6) == 0) {
			bitmap = calloc((size_t)(bh > 0 ? bh : 1) * 16, 1);
		} else if (in && strncmp(line, "ENDCHAR", 7) == 0) {
			if (encoding >= 0) {
				gs = realloc(gs, (size_t)(ng + 1) * sizeof *gs);
				gs[ng].cp = encoding;
				gs[ng].dw = bbox_w ? bbox_w : bw;
				gs[ng].bits = bitmap;
				gs[ng].rows = rows;
				gs[ng].bw = bw;
				ng++;
				bitmap = NULL;
			}
			in = 0;
		} else if (in && bitmap && isxdigit((unsigned char)line[0])) {
			unsigned v = 0;
			sscanf(line, "%x", &v);
			int nbytes = bw > 0 ? (bw + 7) / 8 : 1;
			for (int b = nbytes - 1; b >= 0; b--)
				bitmap[rows * 16 + b] = (uint8_t)((v >> (8 * (nbytes - 1 - b))) & 0xff);
			/* store the hex value big-endian into the row */
			rows++;
		}
	}
	fclose(f);
	if (w <= 0 || h <= 0) {
		snprintf(err, errlen, "invalid character size (%ix%i)", w, h);
		free(gs);
		return -1;
	}
	/* pft payload: glyph count, cell size, then codepoints and 1-bit rows. */
	buf_add_u16(out, (uint16_t)w);
	buf_add_u16(out, (uint16_t)h);
	buf_add_u16(out, (uint16_t)ng);
	buf_add_u16(out, 0);
	for (int i = 0; i < ng; i++) {
		buf_add_u32(out, (uint32_t)gs[i].cp);
		buf_add_u16(out, (uint16_t)gs[i].dw);
		buf_add_u16(out, (uint16_t)gs[i].rows);
		int stride = gs[i].bw > 0 ? (gs[i].bw + 7) / 8 : 1;
		for (int r = 0; r < gs[i].rows; r++)
			buf_add(out, gs[i].bits + r * 16, (size_t)stride);
		free(gs[i].bits);
	}
	free(gs);
	if (gw)
		*gw = w;
	if (gh)
		*gh = h;
	(void)nchars;
	return 0;
}

static int unwrap_playdate(const uint8_t *data, size_t len, const char *kind,
			   Buf *raw, char *err, size_t errlen)
{
	if (len < 16 || memcmp(data, "Playdate", 8) != 0 || memcmp(data + 8, kind, 4) != 0) {
		snprintf(err, errlen, "not a playdate %s file", kind);
		return -1;
	}
	uint32_t flags = (uint32_t)data[12] | ((uint32_t)data[13] << 8) |
			 ((uint32_t)data[14] << 16) | ((uint32_t)data[15] << 24);
	if (flags & 0x80000000u) {
		if (len < 20) {
			snprintf(err, errlen, "truncated");
			return -1;
		}
		z_stream z;
		memset(&z, 0, sizeof z);
		if (inflateInit(&z) != Z_OK)
			return -1;
		const uint8_t *src = data + 20;
		/* width/height may follow the size; strings/audio do not use them
		 * the same way. Try inflate from offset 16+4 first, then 16+16. */
		size_t off = 20;
		int ok = 0;
		for (int attempt = 0; attempt < 2 && !ok; attempt++) {
			off = attempt == 0 ? 20 : 32;
			if (off >= len)
				continue;
			inflateReset(&z);
			buf_init(raw);
			z.next_in = (Bytef *)(data + off);
			z.avail_in = (uInt)(len - off);
			int rc;
			do {
				buf_reserve(raw, 4096);
				z.next_out = raw->data + raw->len;
				z.avail_out = (uInt)(raw->cap - raw->len);
				size_t before = raw->len;
				rc = inflate(&z, Z_NO_FLUSH);
				raw->len = raw->cap - z.avail_out;
				(void)before;
				if (rc != Z_OK && rc != Z_STREAM_END)
					break;
			} while (rc != Z_STREAM_END);
			if (rc == Z_STREAM_END)
				ok = 1;
			else
				buf_free(raw);
		}
		inflateEnd(&z);
		if (!ok) {
			snprintf(err, errlen, "inflate failed");
			return -1;
		}
	} else {
		buf_add(raw, data + 16, len - 16);
	}
	return 0;
}

int pds_to_text(const uint8_t *data, size_t len, Buf *text, char *err, size_t errlen)
{
	Buf raw;
	buf_init(&raw);
	if (unwrap_playdate(data, len, " STR", &raw, err, errlen))
		return -1;
	if (raw.len < 4) {
		buf_free(&raw);
		return 0;
	}
	uint16_t count = (uint16_t)(raw.data[0] | (raw.data[1] << 8));
	size_t off = 4 + (count > 0 ? (size_t)(count - 1) * 4 : 0);
	for (uint16_t i = 0; i < count; i++) {
		if (off >= raw.len)
			break;
		const char *key = (const char *)raw.data + off;
		size_t kl = strnlen(key, raw.len - off);
		off += kl + 1;
		if (off >= raw.len)
			break;
		const char *val = (const char *)raw.data + off;
		size_t vl = strnlen(val, raw.len - off);
		off += vl + 1;
		buf_add(text, "\"", 1);
		for (size_t k = 0; k < kl; k++) {
			char c = key[k];
			if (c == '\n')
				buf_add(text, "\\n", 2);
			else if (c == '\r')
				buf_add(text, "\\r", 2);
			else if (c == '\t')
				buf_add(text, "\\t", 2);
			else if (c == '"')
				buf_add(text, "\\\"", 2);
			else
				buf_add_byte(text, (uint8_t)c);
		}
		buf_add(text, "\" = \"", 5);
		for (size_t k = 0; k < vl; k++) {
			char c = val[k];
			if (c == '\n')
				buf_add(text, "\\n", 2);
			else if (c == '\r')
				buf_add(text, "\\r", 2);
			else if (c == '\t')
				buf_add(text, "\\t", 2);
			else if (c == '"')
				buf_add(text, "\\\"", 2);
			else
				buf_add_byte(text, (uint8_t)c);
		}
		buf_add(text, "\"\n", 2);
	}
	buf_free(&raw);
	return 0;
}

static const int ima_step[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41,
	45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190,
	209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724,
	796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499,
	2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845,
	8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385,
	24623, 27086, 29794, 32767
};

static const int ima_index[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8
};

static void ima_apply(int *pred, int *idx, int n)
{
	n &= 15;
	if (*idx < 0)
		*idx = 0;
	if (*idx > 88)
		*idx = 88;
	int step = ima_step[*idx];
	int diff = step >> 3;
	if (n & 1)
		diff += step >> 2;
	if (n & 2)
		diff += step >> 1;
	if (n & 4)
		diff += step;
	if (n & 8)
		*pred -= diff;
	else
		*pred += diff;
	if (*pred > 32767)
		*pred = 32767;
	if (*pred < -32768)
		*pred = -32768;
	*idx += ima_index[n];
	if (*idx < 0)
		*idx = 0;
	if (*idx > 88)
		*idx = 88;
}

static void put_s16(Buf *b, int v)
{
	buf_add_byte(b, (uint8_t)v);
	buf_add_byte(b, (uint8_t)(v >> 8));
}

/* Payload is the block size, then IMA blocks. Mono bytes are nibble-swapped
 * (high nibble first). Stereo bytes are one sample pair, left in the high nibble. */
static int adpcm_to_pcm(const uint8_t *p, size_t n, int stereo, Buf *pcm, char *err, size_t errlen)
{
	if (n < 6) {
		snprintf(err, errlen, "truncated adpcm");
		return -1;
	}
	unsigned block = (unsigned)p[0] | ((unsigned)p[1] << 8);
	if (block < (stereo ? 8u : 4u)) {
		snprintf(err, errlen, "bad adpcm block size");
		return -1;
	}
	size_t i = 2;
	while (i < n) {
		size_t end = i + block;
		if (end > n)
			end = n;
		if (stereo) {
			if (end < i + 8)
				break;
			int lp = (int16_t)(p[i] | (p[i + 1] << 8));
			int li = p[i + 2];
			int rp = (int16_t)(p[i + 4] | (p[i + 5] << 8));
			int ri = p[i + 6];
			put_s16(pcm, lp);
			put_s16(pcm, rp);
			for (size_t k = i + 8; k < end; k++) {
				ima_apply(&lp, &li, p[k] >> 4);
				ima_apply(&rp, &ri, p[k] & 0xf);
				put_s16(pcm, lp);
				put_s16(pcm, rp);
			}
		} else {
			if (end < i + 4)
				break;
			int pred = (int16_t)(p[i] | (p[i + 1] << 8));
			int idx = p[i + 2];
			put_s16(pcm, pred);
			for (size_t k = i + 4; k < end; k++) {
				ima_apply(&pred, &idx, p[k] >> 4);
				put_s16(pcm, pred);
				ima_apply(&pred, &idx, p[k] & 0xf);
				put_s16(pcm, pred);
			}
		}
		i = end;
	}
	return 0;
}

int pda_to_wav(const uint8_t *data, size_t len, Buf *wav, char *err, size_t errlen)
{
	Buf raw;
	buf_init(&raw);
	if (len < 16) {
		snprintf(err, errlen, "truncated");
		return -1;
	}
	uint32_t flags = (uint32_t)data[12] | ((uint32_t)data[13] << 8) |
			 ((uint32_t)data[14] << 16) | ((uint32_t)data[15] << 24);
	if (unwrap_playdate(data, len, " AUD", &raw, err, errlen))
		return -1;
	unsigned fmt = (flags >> 24) & 0x7fu;
	uint32_t rate = flags & 0x00ffffffu;
	if (rate == 0 || raw.len == 0) {
		snprintf(err, errlen, "audio header has no sample rate");
		buf_free(&raw);
		return -1;
	}
	unsigned channels = (fmt == 1 || fmt == 3 || fmt == 5) ? 2u : 1u;
	unsigned bits = (fmt <= 1) ? 8u : 16u;
	Buf pcm;
	buf_init(&pcm);
	int rc = 0;
	if (fmt <= 1) {
		for (size_t i = 0; i < raw.len; i++)
			buf_add_byte(&pcm, (uint8_t)(raw.data[i] + 0x80));
	} else if (fmt == 2 || fmt == 3) {
		buf_add(&pcm, raw.data, raw.len & ~(size_t)1);
	} else if (fmt == 4 || fmt == 5) {
		rc = adpcm_to_pcm(raw.data, raw.len, fmt == 5, &pcm, err, errlen);
	} else {
		snprintf(err, errlen, "unknown audio format %u", fmt);
		rc = -1;
	}
	buf_free(&raw);
	if (rc || pcm.len == 0) {
		buf_free(&pcm);
		if (!rc)
			snprintf(err, errlen, "Didn't find data in audio file");
		return -1;
	}
	uint32_t nbytes = (uint32_t)pcm.len;
	buf_add(wav, "RIFF", 4);
	buf_add_u32(wav, 36 + nbytes);
	buf_add(wav, "WAVE", 4);
	buf_add(wav, "fmt ", 4);
	buf_add_u32(wav, 16);
	buf_add_u16(wav, 1);
	buf_add_u16(wav, (uint16_t)channels);
	buf_add_u32(wav, rate);
	buf_add_u32(wav, rate * channels * bits / 8);
	buf_add_u16(wav, (uint16_t)(channels * bits / 8));
	buf_add_u16(wav, (uint16_t)bits);
	buf_add(wav, "data", 4);
	buf_add_u32(wav, nbytes);
	buf_add(wav, pcm.data, pcm.len);
	buf_free(&pcm);
	return 0;
}
