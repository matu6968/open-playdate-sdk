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

#ifndef PD_BYTECODE_H
#define PD_BYTECODE_H

#include "buf.h"

/* Compile Lua source with 32-bit Lua 5.4.3 and remap opcodes to the
 * Playdate set (LOADFALSE/LFALSESKIP removed; true/false use 0x53/0x51). */
int compile_lua(const char *source, size_t srclen, const char *chunkname,
		int strip, Buf *out, char *err, size_t errlen);

#endif
