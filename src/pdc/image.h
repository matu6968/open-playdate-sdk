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

#ifndef PD_IMAGE_H
#define PD_IMAGE_H

#include "buf.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
	int w, h;
	int has_mask;
	uint8_t *px; /* w*h luma, then w*h mask if has_mask */
} Image;

void image_free(Image *im);

int image_load_png(Image *im, const char *path, char *err, size_t errlen);
int image_load_gif(Image *im, const char *path, char *err, size_t errlen);
int image_load_rgba(Image *im, int w, int h, const uint8_t *rgba);

/* Cell bytes (header + planes), and the full image width/height. */
int image_compile_cell(const Image *im, int frame, int cell_w, int cell_h,
		       Buf *cell, int *full_w, int *full_h);

int image_write_pdi(const Image *im, const char *path, int compress,
		    char *err, size_t errlen);

/* Image table: frames side by side in one bitmap, cell size cell_w x cell_h. */
int image_write_pdt(const Image *im, int cell_w, int cell_h, const char *path,
		    int compress, char *err, size_t errlen);

/* Dependent .fnt plus an image-table bitmap. */
int image_write_pft(const Image *im, int cell_w, int cell_h, const char *fnt_path,
		    const char *path, int compress, char *err, size_t errlen);

typedef struct {
	int w, h;
	int cell_w, cell_h;
	int nframes;
	uint8_t *rgba; /* w*h*4 */
} Decoded;

void decoded_free(Decoded *d);
int image_read_compiled(const uint8_t *data, size_t len, Decoded *d,
			char *err, size_t errlen);
int decoded_write_png(const Decoded *d, const char *path, char *err, size_t errlen);

#endif
