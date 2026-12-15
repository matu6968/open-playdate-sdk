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

#ifndef PD_BUF_H
#define PD_BUF_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint8_t *data;
	size_t len;
	size_t cap;
} Buf;

void buf_init(Buf *b);
void buf_free(Buf *b);
void buf_reserve(Buf *b, size_t n);
void buf_add(Buf *b, const void *p, size_t n);
void buf_add_byte(Buf *b, uint8_t v);
void buf_add_u16(Buf *b, uint16_t v);
void buf_add_u32(Buf *b, uint32_t v);
void buf_insert_u32(Buf *b, size_t at, uint32_t v);
int buf_compress(Buf *b, int level, char *err, size_t errlen);
int buf_write(const Buf *b, const char *path, char *err, size_t errlen);
int buf_read_file(Buf *b, const char *path, char *err, size_t errlen);

#endif
