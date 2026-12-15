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

#include "bytecode.h"

#include "lua.h"
#include "lauxlib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LUA_VNIL 0
#define LUA_VFALSE 1
#define LUA_VTRUE (1 | (1 << 4))
#define LUA_VNUMINT 3
#define LUA_VNUMFLT (3 | (1 << 4))
#define LUA_VSHRSTR 4
#define LUA_VLNGSTR (4 | (1 << 4))

static int writer(lua_State *L, const void *p, size_t sz, void *ud)
{
	(void)L;
	buf_add((Buf *)ud, p, sz);
	return 0;
}

static uint32_t remap_word(uint32_t w)
{
	unsigned op = w & 0x7f;
	unsigned nop;
	if (op == 5)
		nop = 0x51; /* LOADFALSE */
	else if (op == 6)
		nop = 0x52; /* LFALSESKIP */
	else if (op == 7)
		nop = 0x53; /* LOADTRUE */
	else if (op > 6)
		nop = op - 2;
	else
		nop = op;
	return (w & ~0x7fu) | nop;
}

typedef struct {
	const uint8_t *in;
	size_t len;
	size_t i;
	Buf *out;
	char *err;
	size_t errlen;
	int failed;
} Rd;

static int rd_varint(Rd *r, uint32_t *v)
{
	uint32_t x = 0;
	int sh = 0;
	for (;;) {
		if (r->i >= r->len) {
			snprintf(r->err, r->errlen, "truncated lua bytecode");
			r->failed = 1;
			return -1;
		}
		uint8_t b = r->in[r->i++];
		x |= (uint32_t)(b & 0x7f) << sh;
		if (b & 0x80) {
			*v = x;
			return 0;
		}
		sh += 7;
		if (sh > 28) {
			snprintf(r->err, r->errlen, "bad lua size");
			r->failed = 1;
			return -1;
		}
	}
}

static int rd_copy(Rd *r, size_t n)
{
	if (r->i + n > r->len) {
		snprintf(r->err, r->errlen, "truncated lua bytecode");
		r->failed = 1;
		return -1;
	}
	buf_add(r->out, r->in + r->i, n);
	r->i += n;
	return 0;
}

static int rd_proto(Rd *r);

static int rd_string_body(Rd *r, uint32_t n)
{
	if (n == 0)
		return 0;
	return rd_copy(r, n - 1);
}

static int rd_proto(Rd *r)
{
	uint32_t n, ns, nk, nu, np;
	if (rd_varint(r, &n))
		return -1;
	buf_add(r->out, r->in + (r->i - 1), 1); /* last varint byte already consumed; re-copy whole varint below is wrong */

	/* The varint was consumed without copying. Re-emit it. */
	r->out->len -= 1;
	{
		uint32_t x = n;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	if (n && rd_copy(r, n - 1))
		return -1;
	if (rd_varint(r, &n))
		return -1;
	{
		uint32_t x = n;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	if (rd_varint(r, &n))
		return -1;
	{
		uint32_t x = n;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	if (rd_copy(r, 3))
		return -1;
	if (rd_varint(r, &ns))
		return -1;
	{
		uint32_t x = ns;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	for (uint32_t c = 0; c < ns; c++) {
		if (r->i + 4 > r->len) {
			snprintf(r->err, r->errlen, "truncated lua code");
			return -1;
		}
		uint32_t w = (uint32_t)r->in[r->i] | ((uint32_t)r->in[r->i + 1] << 8) |
			     ((uint32_t)r->in[r->i + 2] << 16) | ((uint32_t)r->in[r->i + 3] << 24);
		r->i += 4;
		w = remap_word(w);
		buf_add_u32(r->out, w);
	}
	if (rd_varint(r, &nk))
		return -1;
	{
		uint32_t x = nk;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	for (uint32_t c = 0; c < nk; c++) {
		if (r->i >= r->len)
			return -1;
		uint8_t tt = r->in[r->i];
		if (rd_copy(r, 1))
			return -1;
		if (tt == LUA_VNUMFLT || tt == LUA_VNUMINT) {
			if (rd_copy(r, 4))
				return -1;
		} else if (tt == LUA_VSHRSTR || tt == LUA_VLNGSTR) {
			uint32_t ln;
			size_t before = r->out->len;
			size_t at = r->i;
			if (rd_varint(r, &ln))
				return -1;
			buf_add(r->out, r->in + at, r->i - at);
			(void)before;
			if (rd_string_body(r, ln))
				return -1;
		} else if (tt != LUA_VNIL && tt != LUA_VFALSE && tt != LUA_VTRUE) {
			snprintf(r->err, r->errlen, "bad lua constant tag %u", tt);
			return -1;
		}
	}
	if (rd_varint(r, &nu))
		return -1;
	{
		uint32_t x = nu;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	if (rd_copy(r, (size_t)nu * 3))
		return -1;
	if (rd_varint(r, &np))
		return -1;
	{
		uint32_t x = np;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	for (uint32_t c = 0; c < np; c++) {
		if (rd_proto(r))
			return -1;
	}
	/* lineinfo */
	if (rd_varint(r, &n))
		return -1;
	{
		uint32_t x = n;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	if (rd_copy(r, n))
		return -1;
	if (rd_varint(r, &n))
		return -1;
	{
		uint32_t x = n;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	for (uint32_t c = 0; c < n; c++) {
		uint32_t dummy;
		size_t at = r->i;
		if (rd_varint(r, &dummy))
			return -1;
		buf_add(r->out, r->in + at, r->i - at);
		at = r->i;
		if (rd_varint(r, &dummy))
			return -1;
		buf_add(r->out, r->in + at, r->i - at);
	}
	if (rd_varint(r, &n))
		return -1;
	{
		uint32_t x = n;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	for (uint32_t c = 0; c < n; c++) {
		uint32_t ln;
		size_t at = r->i;
		if (rd_varint(r, &ln))
			return -1;
		buf_add(r->out, r->in + at, r->i - at);
		if (rd_string_body(r, ln))
			return -1;
		at = r->i;
		if (rd_varint(r, &ln))
			return -1;
		buf_add(r->out, r->in + at, r->i - at);
		at = r->i;
		if (rd_varint(r, &ln))
			return -1;
		buf_add(r->out, r->in + at, r->i - at);
	}
	if (rd_varint(r, &n))
		return -1;
	{
		uint32_t x = n;
		uint8_t tmp[8];
		int k = 0;
		for (;;) {
			tmp[k++] = (uint8_t)(x & 0x7f);
			x >>= 7;
			if (x == 0)
				break;
		}
		tmp[k - 1] |= 0x80;
		buf_add(r->out, tmp, (size_t)k);
	}
	for (uint32_t c = 0; c < n; c++) {
		uint32_t ln;
		size_t at = r->i;
		if (rd_varint(r, &ln))
			return -1;
		buf_add(r->out, r->in + at, r->i - at);
		if (rd_string_body(r, ln))
			return -1;
	}
	return r->failed ? -1 : 0;
}

/* The first rd_varint in rd_proto copies a spurious byte. Rewrite rd_proto
 * cleanly by emitting varints with a helper and never pre-copying. The
 * function above is too tangled; compile_lua uses remap_dump instead. */

static void emit_varint(Buf *o, uint32_t x)
{
	uint8_t tmp[8];
	int n = 0;
	do {
		tmp[n++] = (uint8_t)(x & 0x7f);
		x >>= 7;
	} while (x);
	tmp[0] |= 0x80;
	for (int i = n - 1; i >= 0; i--)
		buf_add_byte(o, tmp[i]);
}

static int take_varint(Rd *r, uint32_t *v)
{
	uint32_t x = 0;
	for (;;) {
		if (r->i >= r->len) {
			snprintf(r->err, r->errlen, "truncated lua bytecode");
			r->failed = 1;
			return -1;
		}
		uint8_t b = r->in[r->i++];
		x = (x << 7) | (uint32_t)(b & 0x7f);
		if (b & 0x80) {
			*v = x;
			return 0;
		}
	}
}

static int remap_proto(Rd *r)
{
	uint32_t n;
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	if (n && rd_copy(r, n - 1))
		return -1;
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	if (rd_copy(r, 3))
		return -1;
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	for (uint32_t c = 0; c < n; c++) {
		if (r->i + 4 > r->len) {
			snprintf(r->err, r->errlen, "truncated lua code");
			return -1;
		}
		uint32_t w = (uint32_t)r->in[r->i] | ((uint32_t)r->in[r->i + 1] << 8) |
			     ((uint32_t)r->in[r->i + 2] << 16) | ((uint32_t)r->in[r->i + 3] << 24);
		r->i += 4;
		buf_add_u32(r->out, remap_word(w));
	}
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	for (uint32_t c = 0; c < n; c++) {
		if (r->i >= r->len)
			return -1;
		uint8_t tt = r->in[r->i++];
		buf_add_byte(r->out, tt);
		if (tt == LUA_VNUMFLT || tt == LUA_VNUMINT) {
			if (rd_copy(r, 4))
				return -1;
		} else if (tt == LUA_VSHRSTR || tt == LUA_VLNGSTR) {
			uint32_t ln;
			if (take_varint(r, &ln))
				return -1;
			emit_varint(r->out, ln);
			if (ln && rd_copy(r, ln - 1))
				return -1;
		} else if (tt != LUA_VNIL && tt != LUA_VFALSE && tt != LUA_VTRUE) {
			snprintf(r->err, r->errlen, "bad lua constant tag %u at %zu", tt, r->i - 1);
			return -1;
		}
	}
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	if (rd_copy(r, (size_t)n * 3))
		return -1;
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	for (uint32_t c = 0; c < n; c++) {
		if (remap_proto(r))
			return -1;
	}
	/* debug: lineinfo, abslineinfo, locvars, upvalue names */
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	if (rd_copy(r, n))
		return -1;
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	for (uint32_t c = 0; c < n; c++) {
		uint32_t a, b;
		if (take_varint(r, &a) || take_varint(r, &b))
			return -1;
		emit_varint(r->out, a);
		emit_varint(r->out, b);
	}
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	for (uint32_t c = 0; c < n; c++) {
		uint32_t ln, a, b;
		if (take_varint(r, &ln))
			return -1;
		emit_varint(r->out, ln);
		if (ln && rd_copy(r, ln - 1))
			return -1;
		if (take_varint(r, &a) || take_varint(r, &b))
			return -1;
		emit_varint(r->out, a);
		emit_varint(r->out, b);
	}
	if (take_varint(r, &n))
		return -1;
	emit_varint(r->out, n);
	for (uint32_t c = 0; c < n; c++) {
		uint32_t ln;
		if (take_varint(r, &ln))
			return -1;
		emit_varint(r->out, ln);
		if (ln && rd_copy(r, ln - 1))
			return -1;
	}
	return 0;
}

static int remap_dump(const Buf *in, Buf *out, char *err, size_t errlen)
{
	if (in->len < 24) {
		snprintf(err, errlen, "truncated lua bytecode");
		return -1;
	}
	buf_add(out, in->data, 24);
	Rd r = {
		.in = in->data,
		.len = in->len,
		.i = 24,
		.out = out,
		.err = err,
		.errlen = errlen,
		.failed = 0
	};
	if (remap_proto(&r))
		return -1;
	return 0;
}

int compile_lua(const char *source, size_t srclen, const char *chunkname,
		int strip, Buf *out, char *err, size_t errlen)
{
	lua_State *L = luaL_newstate();
	if (!L) {
		snprintf(err, errlen, "out of memory");
		return -1;
	}
	int rc = luaL_loadbufferx(L, source, srclen, chunkname, NULL);
	if (rc != LUA_OK) {
		const char *msg = lua_tolstring(L, -1, NULL);
		size_t n = strlen(chunkname);
		if (msg && strncmp(msg, chunkname, n) == 0)
			msg += n;
		snprintf(err, errlen, "%s", msg ? msg : "lua compile failed");
		lua_close(L);
		return -1;
	}
	Buf raw;
	buf_init(&raw);
	if (lua_dump(L, writer, &raw, strip) != 0) {
		snprintf(err, errlen, "lua dump failed");
		buf_free(&raw);
		lua_close(L);
		return -1;
	}
	lua_close(L);
	rc = remap_dump(&raw, out, err, errlen);
	buf_free(&raw);
	return rc;
}
