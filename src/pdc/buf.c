#include "buf.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

void buf_init(Buf *b)
{
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

void buf_free(Buf *b)
{
	free(b->data);
	buf_init(b);
}

void buf_reserve(Buf *b, size_t n)
{
	if (b->len + n <= b->cap)
		return;
	size_t cap = b->cap ? b->cap : 64;
	while (cap < b->len + n)
		cap *= 2;
	uint8_t *p = realloc(b->data, cap);
	if (!p) {
		perror("realloc");
		exit(1);
	}
	b->data = p;
	b->cap = cap;
}

void buf_add(Buf *b, const void *p, size_t n)
{
	buf_reserve(b, n);
	memcpy(b->data + b->len, p, n);
	b->len += n;
}

void buf_add_byte(Buf *b, uint8_t v)
{
	buf_add(b, &v, 1);
}

void buf_add_u16(Buf *b, uint16_t v)
{
	uint8_t d[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
	buf_add(b, d, 2);
}

void buf_add_u32(Buf *b, uint32_t v)
{
	uint8_t d[4] = {
		(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)
	};
	buf_add(b, d, 4);
}

void buf_insert_u32(Buf *b, size_t at, uint32_t v)
{
	buf_reserve(b, 4);
	memmove(b->data + at + 4, b->data + at, b->len - at);
	b->len += 4;
	b->data[at] = (uint8_t)v;
	b->data[at + 1] = (uint8_t)(v >> 8);
	b->data[at + 2] = (uint8_t)(v >> 16);
	b->data[at + 3] = (uint8_t)(v >> 24);
}

int buf_compress(Buf *b, int level, char *err, size_t errlen)
{
	if (b->len == 0) {
		snprintf(err, errlen, "compress failed: buffer is empty");
		return -1;
	}
	uLongf bound = compressBound((uLong)b->len);
	uint8_t *out = malloc(bound);
	if (!out) {
		snprintf(err, errlen, "compress failed: out of memory");
		return -1;
	}
	uLongf dest = bound;
	int z = compress2(out, &dest, b->data, (uLong)b->len, level);
	if (z != Z_OK) {
		free(out);
		snprintf(err, errlen, "compress failed: %i", z);
		return -1;
	}
	free(b->data);
	b->data = out;
	b->len = dest;
	b->cap = bound;
	return 0;
}

int buf_write(const Buf *b, const char *path, char *err, size_t errlen)
{
	FILE *f = fopen(path, "wb");
	if (!f) {
		snprintf(err, errlen, "Couldn't write to file at %s, errno=%i", path, errno);
		return -1;
	}
	if (b->len && fwrite(b->data, 1, b->len, f) != b->len) {
		int e = errno;
		fclose(f);
		snprintf(err, errlen, "Couldn't write to file at %s, errno=%i", path, e);
		return -1;
	}
	fclose(f);
	return 0;
}

int buf_read_file(Buf *b, const char *path, char *err, size_t errlen)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, errlen, "Couldn't open file: %s", path);
		return -1;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		snprintf(err, errlen, "Couldn't open file: %s", path);
		return -1;
	}
	long n = ftell(f);
	if (n < 0) {
		fclose(f);
		snprintf(err, errlen, "Couldn't open file: %s", path);
		return -1;
	}
	rewind(f);
	buf_init(b);
	buf_reserve(b, (size_t)n);
	if (n && fread(b->data, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		buf_free(b);
		snprintf(err, errlen, "Couldn't open file: %s", path);
		return -1;
	}
	b->len = (size_t)n;
	fclose(f);
	return 0;
}
