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

#ifndef PD_ASSETS_H
#define PD_ASSETS_H

#include "buf.h"

int compile_strings_file(const char *path, Buf *out, char *err, size_t errlen);
int compile_wav_file(const char *path, Buf *out, uint32_t *rate_and_format,
		     char *err, size_t errlen);
int compile_pdex(const char *elf_path, Buf *out, char *err, size_t errlen);
int compile_bdf_file(const char *path, Buf *out, int *gw, int *gh,
		     char *err, size_t errlen);

/* Wrapped Playdate container: ident is 4 bytes like " STR". */
int write_playdate_file(const char *path, const char *ident4, Buf *payload,
			int w, int h, int compress, int force_raw,
			uint32_t base_flags, char *err, size_t errlen);

int pds_to_text(const uint8_t *data, size_t len, Buf *text, char *err, size_t errlen);
int pda_to_wav(const uint8_t *data, size_t len, Buf *wav, char *err, size_t errlen);

#endif
