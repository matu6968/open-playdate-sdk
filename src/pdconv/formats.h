#ifndef PDCONV_FORMATS_H
#define PDCONV_FORMATS_H

#include <stddef.h>
#include <stdint.h>

/* Write numbered PNG frames and a video.txt next to them. */
int pdv_export(const uint8_t *data, size_t len, const char *outdir, char *err, size_t errlen);

/* Write a .fnt-style listing and a glyph sheet PNG. */
int pft_export(const uint8_t *data, size_t len, const char *stem, char *err, size_t errlen);

/* .pdos is a zip. List member names and sizes. Does not decrypt firmware. */
int pdos_list(const uint8_t *data, size_t len, const char *outpath, char *err, size_t errlen);

/* System .rle screens. Starting color is the first byte; runs fill a 400x240 bitmap. */
int rle_export(const uint8_t *data, size_t len, const char *pngpath, char *err, size_t errlen);

#endif
