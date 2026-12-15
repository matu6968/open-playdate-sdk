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
#include "bytecode.h"
#include "image.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PDXVERSION 30101
#define BUILD_EPOCH 0x386d4380

static const char *known_files[] = {
	"pdxinfo", "metadata.json", "pdex.dylib", "pdex.so", "pdex.dll"
};
static const char *known_suffixes[] = {
	".pdv", ".pvs", "card-highlighted/animation.txt",
	"icon-highlighted/animation.txt", ".mid", ".mp3", ".json"
};
static const char *device_bins[] = {
	"pdex.elf", "pdex.bin", "pdex.dylib", "pdex.so", "pdex.dll"
};

static int noteskip;

static void usage(const char *argv0)
{
	printf("usage: %s [-sdkpath <path>] [-I <path>] [-s] [-u] [-m] [--version] <input> [output]\n", argv0);
	puts("  input: folder containing scripts and assets (or lua source, with -m flag)");
	puts("  output: folder for compiled game resources (will be created, defaults to <input>.pdx)");
	puts("  -sdkpath: use the SDK at the given path instead of the default");
	puts("  -I/--libpath: add the given path to the list of folders to search when resolving imports");
	puts("  -s/--strip: strip debug symbols");
	puts("  -u/--no-compress: don't compress output files");
	puts("  -m/--main: compile lua script at <input> as if it were main.lua");
	puts("  -v/--verbose: verbose mode, gives info about what the compiler is doing");
	puts("  -q/--quiet: quiet mode, suppresses non-error output");
	puts("  -k/--skip-unknown: skip unrecognized files instead of copying them to the pdx folder");
	puts("  --check-fonts: perform additional validation on font data (may produce false warnings)");
	puts("  --version: show pdxversion");
}

static int ends_with(const char *s, const char *suf)
{
	size_t n = strlen(s), m = strlen(suf);
	return n >= m && strcmp(s + n - m, suf) == 0;
}

static char *xstrdup(const char *s)
{
	char *p = strdup(s ? s : "");
	if (!p) {
		perror("strdup");
		exit(1);
	}
	return p;
}

static char *join2(const char *a, const char *b)
{
	size_t na = strlen(a), nb = strlen(b);
	int slash = na && a[na - 1] != '/';
	char *p = malloc(na + nb + 2);
	memcpy(p, a, na);
	if (slash)
		p[na++] = '/';
	memcpy(p + na, b, nb + 1);
	return p;
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

static char *dir_name_dup(const char *p)
{
	const char *s = strrchr(p, '/');
	if (!s)
		return xstrdup("");
	if (s == p)
		return xstrdup("/");
	size_t n = (size_t)(s - p);
	char *d = malloc(n + 1);
	memcpy(d, p, n);
	d[n] = 0;
	return d;
}

static char *strip_ext(const char *p)
{
	const char *s = strrchr(p, '.');
	const char *sl = strrchr(p, '/');
	if (!s || (sl && s < sl))
		return xstrdup(p);
	size_t n = (size_t)(s - p);
	char *d = malloc(n + 1);
	memcpy(d, p, n);
	d[n] = 0;
	return d;
}

static int is_dir(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int is_file(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int ensure_dir(const char *path)
{
	if (!path || !path[0] || !strcmp(path, "."))
		return 0;
	if (is_dir(path))
		return 0;
	char *parent = dir_name_dup(path);
	if (parent[0] && strcmp(parent, path) != 0 && ensure_dir(parent) < 0) {
		free(parent);
		return -1;
	}
	free(parent);
	if (mkdir(path, 0777) == 0 || errno == EEXIST)
		return 0;
	return -1;
}

typedef struct {
	char **v;
	int n;
} StrList;

static void list_add(StrList *l, const char *s)
{
	for (int i = 0; i < l->n; i++)
		if (strcmp(l->v[i], s) == 0)
			return;
	l->v = realloc(l->v, (size_t)(l->n + 1) * sizeof(char *));
	l->v[l->n++] = xstrdup(s);
}

static int list_has(const StrList *l, const char *s)
{
	for (int i = 0; i < l->n; i++)
		if (strcmp(l->v[i], s) == 0)
			return 1;
	return 0;
}

typedef struct {
	int strip, compress, verbose, quiet, skip_unknown, check_fonts, as_main;
	char *sdk;
	char *input;
	char *output;
	char *main_name;
	StrList libs;
	StrList bundled;
	char err[1024];
} Comp;

static int copy_file(const char *from, const char *to, char *err, size_t errlen)
{
	char *dir = dir_name_dup(to);
	if (dir[0] && ensure_dir(dir) < 0) {
		snprintf(err, errlen, "Couldn't create folder at %s, errno=%i", dir, errno);
		free(dir);
		return -1;
	}
	free(dir);
	FILE *in = fopen(from, "rb");
	FILE *out = fopen(to, "wb");
	if (!in || !out) {
		if (in)
			fclose(in);
		if (out)
			fclose(out);
		snprintf(err, errlen, "Couldn't write to file at %s, errno=%i", to, errno);
		return -1;
	}
	char buf[8192];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			fclose(in);
			fclose(out);
			snprintf(err, errlen, "Couldn't write to file at %s, errno=%i", to, errno);
			return -1;
		}
	}
	fclose(in);
	fclose(out);
	return 0;
}

static void add_build_data(Comp *c)
{
	char *path = join2(c->output, "pdxinfo");
	Buf b;
	buf_init(&b);
	FILE *f = fopen(path, "rb");
	if (f) {
		char tmp[1024];
		size_t n;
		while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
			buf_add(&b, tmp, n);
		fclose(f);
	}
	if (b.len > 0 && b.data[b.len - 1] != '\n')
		buf_add_byte(&b, '\n');
	char line[128];
	snprintf(line, sizeof line, "pdxversion=%d\n", PDXVERSION);
	buf_add(&b, line, strlen(line));
	snprintf(line, sizeof line, "buildtime=%ld\n", (long)(time(NULL) - BUILD_EPOCH));
	buf_add(&b, line, strlen(line));
	buf_write(&b, path, c->err, sizeof c->err);
	buf_free(&b);
	free(path);
}

typedef struct {
	char *path;
	char *rel;
	int line;
	int lit_at;
	int lit_len;
} Import;

static int scan_imports(const char *src, size_t n, Import **out, int *nout, const char *rel)
{
	int i = 0, line = 1;
	while (i < (int)n) {
		if (src[i] == '-' && i + 1 < (int)n && src[i + 1] == '-') {
			i += 2;
			while (i < (int)n && src[i] != '\n')
				i++;
			continue;
		}
		if (src[i] == '-' && i + 1 < (int)n && src[i + 1] == '[') {
			i += 2;
			int eq = 0;
			while (i < (int)n && src[i] == '=') {
				eq++;
				i++;
			}
			if (i < (int)n && src[i] == '[') {
				i++;
				for (;;) {
					if (i >= (int)n)
						break;
					if (src[i] == '\n')
						line++;
					if (src[i] == ']') {
						int j = 1;
						while (j <= eq && i + j < (int)n && src[i + j] == '=')
							j++;
						if (j == eq + 1 && i + j < (int)n && src[i + j] == ']') {
							i += j + 1;
							break;
						}
					}
					i++;
				}
				continue;
			}
		}
		if (src[i] == '"' || src[i] == '\'') {
			char q = src[i++];
			while (i < (int)n && src[i] != q) {
				if (src[i] == '\\')
					i++;
				if (i < (int)n)
					i++;
			}
			if (i < (int)n)
				i++;
			continue;
		}
		if (isalpha((unsigned char)src[i]) || src[i] == '_') {
			int s = i;
			while (i < (int)n && (isalnum((unsigned char)src[i]) || src[i] == '_'))
				i++;
			if (i - s == 6 && memcmp(src + s, "import", 6) == 0) {
				int j = i;
				while (j < (int)n && isspace((unsigned char)src[j])) {
					if (src[j] == '\n')
						line++;
					j++;
				}
				if (j < (int)n && src[j] == '(') {
					j++;
					while (j < (int)n && isspace((unsigned char)src[j]))
						j++;
				}
				if (j < (int)n && (src[j] == '"' || src[j] == '\'')) {
					char q = src[j++];
					int a = j;
					while (j < (int)n && src[j] != q) {
						if (src[j] == '\\')
							j++;
						if (j < (int)n)
							j++;
					}
					int len = j - a;
					char *lit = malloc((size_t)len + 1);
					memcpy(lit, src + a, (size_t)len);
					lit[len] = 0;
					*out = realloc(*out, (size_t)(*nout + 1) * sizeof(Import));
					(*out)[*nout].path = lit;
					(*out)[*nout].rel = xstrdup(rel);
					(*out)[*nout].line = line;
					(*out)[*nout].lit_at = a;
					(*out)[*nout].lit_len = len;
					(*nout)++;
				}
			}
			continue;
		}
		if (src[i] == '\n')
			line++;
		i++;
	}
	return 0;
}

static int locate_lua(Comp *c, const char *from_rel, const char *spec, char **full, char **mod)
{
	char *name = xstrdup(spec);
	size_t ln = strlen(name);
	if (ln > 4 && strcmp(name + ln - 4, ".lua") == 0)
		name[ln - 4] = 0;
	const char *try_name = name[0] == '/' ? name + 1 : name;
	char *candidates[64];
	int nc = 0;
	char *from_dir = dir_name_dup(from_rel);
	if (from_dir[0] && name[0] != '/') {
		candidates[nc++] = join2(c->input, join2(from_dir, try_name));
	}
	candidates[nc++] = join2(c->input, try_name);
	for (int i = 0; i < c->libs.n && nc < 60; i++)
		candidates[nc++] = join2(c->libs.v[i], try_name);
	if (c->sdk && c->sdk[0] && nc < 62)
		candidates[nc++] = join2(c->sdk, try_name);
	free(from_dir);
	for (int i = 0; i < nc; i++) {
		char *lua = malloc(strlen(candidates[i]) + 5);
		sprintf(lua, "%s.lua", candidates[i]);
		if (is_file(lua)) {
			*full = lua;
			*mod = xstrdup(try_name);
			for (int k = 0; k < nc; k++)
				free(candidates[k]);
			free(name);
			return 1;
		}
		free(lua);
	}
	for (int i = 0; i < nc; i++)
		free(candidates[i]);
	free(name);
	return 0;
}

static int is_media_spec(const char *spec)
{
	return ends_with(spec, ".png") || ends_with(spec, ".gif") || ends_with(spec, ".wav") ||
	       ends_with(spec, ".strings") || ends_with(spec, ".bdf") || ends_with(spec, ".fnt");
}

/* Same search as locate_lua, but the import already names the file. */
static int locate_media(Comp *c, const char *from_rel, const char *spec, char **full)
{
	const char *try_name = spec[0] == '/' ? spec + 1 : spec;
	char *candidates[64];
	int nc = 0;
	char *from_dir = dir_name_dup(from_rel);
	if (from_dir[0] && spec[0] != '/') {
		char *rel = join2(from_dir, try_name);
		candidates[nc++] = join2(c->input, rel);
		free(rel);
	}
	candidates[nc++] = join2(c->input, try_name);
	for (int i = 0; i < c->libs.n && nc < 60; i++)
		candidates[nc++] = join2(c->libs.v[i], try_name);
	if (c->sdk && c->sdk[0] && nc < 62)
		candidates[nc++] = join2(c->sdk, try_name);
	free(from_dir);
	for (int i = 0; i < nc; i++) {
		if (is_file(candidates[i])) {
			*full = candidates[i];
			for (int k = 0; k < nc; k++)
				if (k != i)
					free(candidates[k]);
			return 1;
		}
	}
	for (int i = 0; i < nc; i++)
		free(candidates[i]);
	return 0;
}

static int keyword_at(const char *src, size_t n, size_t i, const char *kw)
{
	size_t L = strlen(kw);
	if (i + L > n || memcmp(src + i, kw, L) != 0)
		return 0;
	if (i > 0 && (isalnum((unsigned char)src[i - 1]) || src[i - 1] == '_'))
		return 0;
	if (i + L < n && (isalnum((unsigned char)src[i + L]) || src[i + L] == '_'))
		return 0;
	return 1;
}

/* A compound assignment after a line break, ';', ')', or a block keyword is a
 * statement. In any other spot (a call argument, for example) it is an
 * expression and has to yield the value that was just stored.
 */
static int compound_is_statement(const char *src, size_t lhs_start)
{
	size_t p = lhs_start;
	while (p > 0 && (src[p - 1] == ' ' || src[p - 1] == '\t' || src[p - 1] == '\r'))
		p--;
	if (p == 0)
		return 1;
	char c = src[p - 1];
	if (c == '\n' || c == ';' || c == ')')
		return 1;
	static const char *kws[] = { "then", "else", "do", "repeat", "end" };
	for (int k = 0; k < 5; k++) {
		size_t L = strlen(kws[k]);
		if (p < L || memcmp(src + p - L, kws[k], L) != 0)
			continue;
		if (p > L && (isalnum((unsigned char)src[p - L - 1]) || src[p - L - 1] == '_'))
			continue;
		return 1;
	}
	return 0;
}

/* Playdate accepts += -= *= /= //= %= and compiles them like `lhs = lhs op rhs`. */
static char *desugar_compounds(const char *src, size_t n)
{
	const char *ops[] = { "//=", "+=", "-=", "*=", "/=", "%=" };
	const char *rep[] = { "//", "+", "-", "*", "/", "%" };
	char *out = malloc(n * 32 + 256);
	size_t o = 0;
	size_t i = 0;
	while (i < n) {
		if (src[i] == '-' && i + 1 < n && src[i + 1] == '-') {
			while (i < n && src[i] != '\n')
				out[o++] = src[i++];
			continue;
		}
		if (src[i] == '"' || src[i] == '\'') {
			char q = src[i];
			out[o++] = src[i++];
			while (i < n && src[i] != q) {
				if (src[i] == '\\' && i + 1 < n)
					out[o++] = src[i++];
				out[o++] = src[i++];
			}
			if (i < n)
				out[o++] = src[i++];
			continue;
		}
		int which = -1;
		for (int k = 0; k < 6; k++) {
			size_t L = strlen(ops[k]);
			if (i + L <= n && memcmp(src + i, ops[k], L) == 0) {
				which = k;
				break;
			}
		}
		if (which < 0) {
			out[o++] = src[i++];
			continue;
		}
		size_t op_at = i;
		size_t lhs_end = op_at;
		while (lhs_end > 0 && isspace((unsigned char)src[lhs_end - 1]))
			lhs_end--;
		size_t lhs_start = lhs_end;
		if (lhs_start > 0 && src[lhs_start - 1] == ']') {
			int depth = 1;
			lhs_start--;
			while (lhs_start > 0 && depth) {
				lhs_start--;
				if (src[lhs_start] == ']')
					depth++;
				else if (src[lhs_start] == '[')
					depth--;
			}
		}
		while (lhs_start > 0) {
			size_t t = lhs_start;
			while (t > 0 && (isalnum((unsigned char)src[t - 1]) || src[t - 1] == '_'))
				t--;
			if (t == lhs_start)
				break;
			lhs_start = t;
			if (lhs_start > 0 && src[lhs_start - 1] == '.') {
				lhs_start--;
				continue;
			}
			if (lhs_start > 0 && src[lhs_start - 1] == ']') {
				int depth = 1;
				lhs_start--;
				while (lhs_start > 0 && depth) {
					lhs_start--;
					if (src[lhs_start] == ']')
						depth++;
					else if (src[lhs_start] == '[')
						depth--;
				}
				continue;
			}
			break;
		}
		/* Source was copied 1:1 up to the operator, including the lhs. */
		size_t copied = lhs_end - lhs_start;
		size_t back = op_at - lhs_start;
		if (o >= back)
			o -= back;
		size_t rhs = op_at + strlen(ops[which]);
		int depth = 0;
		size_t rhs_end = rhs;
		while (rhs_end < n) {
			char ch = src[rhs_end];
			if (ch == '"' || ch == '\'') {
				char q = ch;
				rhs_end++;
				while (rhs_end < n && src[rhs_end] != q) {
					if (src[rhs_end] == '\\')
						rhs_end++;
					if (rhs_end < n)
						rhs_end++;
				}
				if (rhs_end < n)
					rhs_end++;
				continue;
			}
			if (ch == '(' || ch == '[' || ch == '{')
				depth++;
			else if (ch == ')' || ch == ']' || ch == '}') {
				if (depth == 0)
					break;
				depth--;
			} else if (depth == 0 && (ch == '\n' || ch == ';' || ch == ','))
				break;
			else if (depth == 0 && ch == '-' && rhs_end + 1 < n && src[rhs_end + 1] == '-')
				break;
			else if (depth == 0 &&
				 (keyword_at(src, n, rhs_end, "else") || keyword_at(src, n, rhs_end, "elseif") ||
				  keyword_at(src, n, rhs_end, "end") || keyword_at(src, n, rhs_end, "until") ||
				  keyword_at(src, n, rhs_end, "then")))
				break;
			rhs_end++;
		}
		while (rhs_end > rhs && isspace((unsigned char)src[rhs_end - 1]))
			rhs_end--;
		int as_stmt = compound_is_statement(src, lhs_start);
		if (!as_stmt) {
			const char *pre = "(function() ";
			size_t pre_n = strlen(pre);
			memcpy(out + o, pre, pre_n);
			o += pre_n;
		}
		memcpy(out + o, src + lhs_start, copied);
		o += copied;
		memcpy(out + o, " = ", 3);
		o += 3;
		memcpy(out + o, src + lhs_start, copied);
		o += copied;
		out[o++] = ' ';
		size_t rl = strlen(rep[which]);
		memcpy(out + o, rep[which], rl);
		o += rl;
		out[o++] = ' ';
		out[o++] = '(';
		memcpy(out + o, src + rhs, rhs_end - rhs);
		o += rhs_end - rhs;
		out[o++] = ')';
		if (!as_stmt) {
			const char *mid = "; return ";
			size_t mid_n = strlen(mid);
			memcpy(out + o, mid, mid_n);
			o += mid_n;
			memcpy(out + o, src + lhs_start, copied);
			o += copied;
			const char *post = " end)()";
			size_t post_n = strlen(post);
			memcpy(out + o, post, post_n);
			o += post_n;
		}
		i = rhs_end;
	}
	out[o] = 0;
	return out;
}

static int compile_media_path(Comp *c, const char *full, const char *rel);

static int compile_one_lua(Comp *c, const char *full, const char *mod, StrList *stack,
			   StrList *done, Buf *pdz);

static int compile_one_lua(Comp *c, const char *full, const char *mod, StrList *stack,
			   StrList *done, Buf *pdz)
{
	if (list_has(done, full))
		return 0;
	if (list_has(stack, full)) {
		snprintf(c->err, sizeof c->err, "circular import: %s", mod);
		return -1;
	}
	list_add(stack, full);
	Buf src;
	if (buf_read_file(&src, full, c->err, sizeof c->err))
		return -1;
	if (src.len >= 2 && ((src.data[0] == 0xff && src.data[1] == 0xfe) ||
			     (src.data[0] == 0xfe && src.data[1] == 0xff))) {
		snprintf(c->err, sizeof c->err, "file at %s looks like UTF-16, please re-save as UTF-8", full);
		buf_free(&src);
		return -1;
	}
	Import *ims = NULL;
	int ni = 0;
	scan_imports((char *)src.data, src.len, &ims, &ni, mod);
	char **child_fulls = calloc((size_t)ni + 1, sizeof(char *));
	char **child_mods = calloc((size_t)ni + 1, sizeof(char *));
	for (int i = 0; i < ni; i++) {
		if (locate_lua(c, ims[i].rel, ims[i].path, &child_fulls[i], &child_mods[i]))
			continue;
		if (is_media_spec(ims[i].path)) {
			char *media = NULL;
			const char *rel = ims[i].path[0] == '/' ? ims[i].path + 1 : ims[i].path;
			if (!locate_media(c, ims[i].rel, ims[i].path, &media)) {
				snprintf(c->err, sizeof c->err, "%s:%i: No such file: %s", full, ims[i].line, ims[i].path);
				buf_free(&src);
				return -1;
			}
			int mrc = compile_media_path(c, media, rel);
			free(media);
			if (mrc) {
				buf_free(&src);
				return -1;
			}
			continue;
		}
		snprintf(c->err, sizeof c->err, "%s:%i: No such file: %s", full, ims[i].line, ims[i].path);
		buf_free(&src);
		return -1;
	}
	for (int i = ni - 1; i >= 0; i--) {
		if (!child_mods[i])
			continue;
		size_t mlen = strlen(child_mods[i]);
		size_t at = (size_t)ims[i].lit_at;
		size_t old = (size_t)ims[i].lit_len;
		if (mlen != old || memcmp(src.data + at, child_mods[i], mlen) != 0) {
			Buf neu;
			buf_init(&neu);
			buf_add(&neu, src.data, at);
			buf_add(&neu, child_mods[i], mlen);
			buf_add(&neu, src.data + at + old, src.len - at - old);
			buf_free(&src);
			src = neu;
		}
	}
	for (int i = 0; i < ni; i++) {
		if (!child_fulls[i])
			continue;
		if (compile_one_lua(c, child_fulls[i], child_mods[i], stack, done, pdz)) {
			buf_free(&src);
			return -1;
		}
		free(child_fulls[i]);
		free(child_mods[i]);
	}
	free(child_fulls);
	free(child_mods);
	if (c->verbose)
		printf("Compiling %s\n", full);
	char chunk[1024];
	snprintf(chunk, sizeof chunk, "@%s.lua", mod);
	char *sugared = desugar_compounds((char *)src.data, src.len);
	Buf luac;
	buf_init(&luac);
	if (compile_lua(sugared, strlen(sugared), chunk, c->strip, &luac, c->err, sizeof c->err)) {
		free(sugared);
		/* prefix with the file path like pdc's "%s:%s" */
		char msg[1024];
		snprintf(msg, sizeof msg, "%s:%s", full, c->err);
		snprintf(c->err, sizeof c->err, "%s", msg);
		buf_free(&src);
		buf_free(&luac);
		return -1;
	}
	free(sugared);
	buf_free(&src);
	Buf entry;
	buf_init(&entry);
	uint32_t raw_len = (uint32_t)luac.len;
	int compressed = c->compress;
	if (compressed) {
		if (buf_compress(&luac, 9, c->err, sizeof c->err)) {
			buf_free(&luac);
			return -1;
		}
	}
	uint32_t elen = (uint32_t)luac.len + (compressed ? 4 : 0);
	uint8_t flags = (uint8_t)(1 | (compressed ? 0x80 : 0));
	buf_add_byte(&entry, flags);
	buf_add_byte(&entry, (uint8_t)elen);
	buf_add_byte(&entry, (uint8_t)(elen >> 8));
	buf_add_byte(&entry, (uint8_t)(elen >> 16));
	buf_add(&entry, mod, strlen(mod) + 1);
	while ((pdz->len + entry.len) & 3)
		buf_add_byte(&entry, 0);
	if (compressed)
		buf_add_u32(&entry, raw_len);
	buf_add(&entry, luac.data, luac.len);
	buf_free(&luac);
	if (entry.len > 0 && pdz->len + entry.len > 0x100000 && c->strip == 0 && c->compress) {
		/* size check uses final pdz; applied by caller */
	}
	buf_add(pdz, entry.data, entry.len);
	buf_free(&entry);
	list_add(done, full);
	list_add(&c->bundled, full);
	return 0;
}

static int emit_pdz(Comp *c, const char *full, const char *mod, const char *out_name)
{
	Buf pdz;
	buf_init(&pdz);
	buf_add(&pdz, "Playdate PDZ", 12);
	buf_add_u32(&pdz, 0);
	StrList stack = { 0 }, done = { 0 };
	if (compile_one_lua(c, full, mod, &stack, &done, &pdz)) {
		buf_free(&pdz);
		return -1;
	}
	if ((int)pdz.len > 0x100000 && c->compress) {
		snprintf(c->err, sizeof c->err, "PDZ file too large! (%d bytes > 1MB)", (int)pdz.len);
		buf_free(&pdz);
		return -1;
	}
	char *path = join2(c->output, out_name);
	char *dir = dir_name_dup(path);
	if (dir[0] && strcmp(dir, c->output) != 0 && ensure_dir(dir) < 0) {
		snprintf(c->err, sizeof c->err, "Couldn't create folder at %s", dir);
		free(dir);
		free(path);
		buf_free(&pdz);
		return -1;
	}
	free(dir);
	int rc = buf_write(&pdz, path, c->err, sizeof c->err);
	free(path);
	buf_free(&pdz);
	return rc;
}

static int known_name(const char *rel)
{
	const char *base = base_name(rel);
	for (size_t i = 0; i < sizeof known_files / sizeof known_files[0]; i++)
		if (strcmp(base, known_files[i]) == 0)
			return 1;
	for (size_t i = 0; i < sizeof known_suffixes / sizeof known_suffixes[0]; i++)
		if (ends_with(rel, known_suffixes[i]))
			return 1;
	return 0;
}

static int parse_table_name(const char *base, int *w, int *h, char *ext)
{
	const char *m = strstr(base, "-table-");
	if (!m)
		return 0;
	if (sscanf(m + 7, "%d-%d.%4s", w, h, ext) < 3)
		return 0;
	if (strcasecmp(ext, "png") && strcasecmp(ext, "gif"))
		return 0;
	return (int)(m - base);
}

static int compile_media_path(Comp *c, const char *full, const char *rel)
{
	const char *base = base_name(rel);
	const char *dot = strrchr(base, '.');
	const char *ext = dot ? dot + 1 : "";
	char *stem = strip_ext(rel);
	char *outpath = NULL;
	int rc = 0;
	if (c->verbose)
		printf("Compiling %s\n", full);
	if (!strcasecmp(ext, "png") || !strcasecmp(ext, "gif")) {
		int tw = 0, th = 0;
		char ebuf[8];
		int table = parse_table_name(base, &tw, &th, ebuf);
		Image im;
		memset(&im, 0, sizeof im);
		if (!strcasecmp(ext, "png"))
			rc = image_load_png(&im, full, c->err, sizeof c->err);
		else
			rc = image_load_gif(&im, full, c->err, sizeof c->err);
		if (rc) {
			free(stem);
			return -1;
		}
		char *outrel = malloc(strlen(stem) + 8);
		char *fntpath = NULL;
		if (table) {
			char *mark = strstr(stem, "-table-");
			if (mark)
				*mark = 0;
			char *relf = malloc(strlen(stem) + 8);
			sprintf(relf, "%s.fnt", stem);
			fntpath = join2(c->input, relf);
			if (!is_file(fntpath)) {
				free(fntpath);
				char *imgdir = dir_name_dup(full);
				char *beside = join2(imgdir, base_name(relf));
				free(imgdir);
				fntpath = is_file(beside) ? beside : NULL;
				if (!fntpath)
					free(beside);
			}
			free(relf);
		}
		sprintf(outrel, "%s.%s", stem, fntpath ? "pft" : (table ? "pdt" : "pdi"));
		outpath = join2(c->output, outrel);
		char *dir = dir_name_dup(outpath);
		if (dir[0] && ensure_dir(dir) < 0) {
			snprintf(c->err, sizeof c->err, "Couldn't create folder at %s, errno=%i", dir, errno);
			rc = -1;
		} else if (fntpath) {
			rc = image_write_pft(&im, tw, th, fntpath, outpath, c->compress, c->err, sizeof c->err);
			list_add(&c->bundled, fntpath);
		} else if (table) {
			rc = image_write_pdt(&im, tw, th, outpath, c->compress, c->err, sizeof c->err);
		} else {
			rc = image_write_pdi(&im, outpath, c->compress, c->err, sizeof c->err);
		}
		free(fntpath);
		free(dir);
		free(outrel);
		image_free(&im);
	} else if (!strcasecmp(ext, "wav")) {
		Buf payload;
		buf_init(&payload);
		uint32_t rf = 0;
		rc = compile_wav_file(full, &payload, &rf, c->err, sizeof c->err);
		if (!rc) {
			char *outrel = malloc(strlen(stem) + 8);
			sprintf(outrel, "%s.pda", stem);
			outpath = join2(c->output, outrel);
			char *dir = dir_name_dup(outpath);
			if (dir[0] && ensure_dir(dir) < 0) {
				snprintf(c->err, sizeof c->err, "Couldn't create folder at %s, errno=%i", dir, errno);
				rc = -1;
			} else
				rc = write_playdate_file(outpath, " AUD", &payload, 0, 0, 0, 1, rf, c->err, sizeof c->err);
			free(dir);
			free(outrel);
		}
		buf_free(&payload);
	} else if (!strcasecmp(ext, "strings")) {
		Buf payload;
		buf_init(&payload);
		rc = compile_strings_file(full, &payload, c->err, sizeof c->err);
		if (!rc && payload.len) {
			char *outrel = malloc(strlen(stem) + 8);
			sprintf(outrel, "%s.pds", stem);
			outpath = join2(c->output, outrel);
			rc = write_playdate_file(outpath, " STR", &payload, 0, 0, c->compress, 0, 0, c->err, sizeof c->err);
			free(outrel);
		}
		buf_free(&payload);
	} else if (!strcasecmp(ext, "bdf")) {
		Buf payload;
		buf_init(&payload);
		int gw = 0, gh = 0;
		rc = compile_bdf_file(full, &payload, &gw, &gh, c->err, sizeof c->err);
		if (!rc) {
			char *outrel = malloc(strlen(stem) + 8);
			sprintf(outrel, "%s.pft", stem);
			outpath = join2(c->output, outrel);
			rc = write_playdate_file(outpath, " FNT", &payload, gw, gh, c->compress, 0, 0, c->err, sizeof c->err);
			free(outrel);
		}
		buf_free(&payload);
	} else if (!strcasecmp(ext, "elf")) {
		Buf payload;
		buf_init(&payload);
		rc = compile_pdex(full, &payload, c->err, sizeof c->err);
		if (!rc) {
			char *outrel = malloc(strlen(stem) + 8);
			sprintf(outrel, "%s.bin", stem);
			outpath = join2(c->output, outrel);
			char *dir = dir_name_dup(outpath);
			if (dir[0])
				ensure_dir(dir);
			free(dir);
			rc = buf_write(&payload, outpath, c->err, sizeof c->err);
			free(outrel);
		} else {
			fprintf(stderr, "ERROR: Can't find or process ELF file: %s\n", full);
		}
		buf_free(&payload);
	} else {
		free(stem);
		return 0;
	}
	free(stem);
	free(outpath);
	return rc;
}

typedef struct {
	char **rels;
	int n;
} Walk;

static void walk_dir(const char *root, const char *rel, Walk *w)
{
	char *path = rel[0] ? join2(root, rel) : xstrdup(root);
	DIR *d = opendir(path);
	if (!d) {
		free(path);
		return;
	}
	struct dirent **names = NULL;
	int n = scandir(path, &names, NULL, alphasort);
	closedir(d);
	if (n < 0) {
		free(path);
		return;
	}
	for (int i = 0; i < n; i++) {
		if (names[i]->d_name[0] == '.') {
			free(names[i]);
			continue;
		}
		char *childrel = rel[0] ? join2(rel, names[i]->d_name) : xstrdup(names[i]->d_name);
		char *child = join2(root, childrel);
		if (is_dir(child)) {
			w->rels = realloc(w->rels, (size_t)(w->n + 1) * sizeof(char *));
			w->rels[w->n++] = childrel;
			walk_dir(root, childrel, w);
		} else if (is_file(child)) {
			w->rels = realloc(w->rels, (size_t)(w->n + 1) * sizeof(char *));
			w->rels[w->n++] = childrel;
		} else {
			free(childrel);
		}
		free(child);
		free(names[i]);
	}
	free(names);
	free(path);
}

static int run(Comp *c)
{
	int created = ensure_dir(c->output);
	if (created < 0) {
		snprintf(c->err, sizeof c->err, "Couldn't create folder at %s", c->output);
		return -1;
	}
	int has_main = 0;
	char *main_path = join2(c->input, c->main_name);
	if (is_file(main_path))
		has_main = 1;
	int has_bin = 0;
	if (!has_main) {
		for (size_t i = 0; i < sizeof device_bins / sizeof device_bins[0]; i++) {
			char *p = join2(c->input, device_bins[i]);
			if (is_file(p))
				has_bin = 1;
			free(p);
		}
		if (!has_bin) {
			if (created)
				rmdir(c->output);
			snprintf(c->err, sizeof c->err, "main.lua or pdex binary required");
			free(main_path);
			return -1;
		}
	}
	if (has_main) {
		char *mod = strip_ext(c->main_name);
		const char *outn = "main.pdz";
		char custom[512];
		if (strcmp(c->main_name, "main.lua") != 0) {
			snprintf(custom, sizeof custom, "%s.pdz", mod);
			outn = custom;
		}
		if (emit_pdz(c, main_path, mod, outn)) {
			free(mod);
			free(main_path);
			return -1;
		}
		if (strcmp(c->main_name, "main.lua") != 0) {
			char *from = join2(c->output, custom);
			char *to = join2(c->output, "main.pdz");
			rename(from, to);
			free(from);
			free(to);
		}
		free(mod);
	}
	free(main_path);

	Walk w = { 0 };
	if (is_dir(c->input))
		walk_dir(c->input, "", &w);
	int saw_pdxinfo = 0;
	for (int i = 0; i < w.n; i++) {
		char *full = join2(c->input, w.rels[i]);
		if (is_dir(full)) {
			char *od = join2(c->output, w.rels[i]);
			if (ensure_dir(od) < 0) {
				snprintf(c->err, sizeof c->err, "mkdir(%s) failed, errno = %i", od, errno);
				free(od);
				free(full);
				return -1;
			}
			free(od);
			free(full);
			continue;
		}
		const char *base = base_name(w.rels[i]);
		if (!strcmp(base, "pdxinfo")) {
			char *to = join2(c->output, w.rels[i]);
			if (copy_file(full, to, c->err, sizeof c->err)) {
				free(to);
				free(full);
				return -1;
			}
			free(to);
			add_build_data(c);
			saw_pdxinfo = 1;
			free(full);
			continue;
		}
		if (ends_with(base, ".lua")) {
			if (strcmp(w.rels[i], c->main_name) == 0 || list_has(&c->bundled, full)) {
				free(full);
				continue;
			}
			char *mod = strip_ext(w.rels[i]);
			char name[512];
			snprintf(name, sizeof name, "%s.pdz", mod);
			if (emit_pdz(c, full, mod, name)) {
				free(mod);
				free(full);
				return -1;
			}
			free(mod);
			free(full);
			continue;
		}
		if (ends_with(base, ".fnt") && list_has(&c->bundled, full)) {
			free(full);
			continue;
		}
		if (ends_with(base, ".png") || ends_with(base, ".gif") || ends_with(base, ".wav") ||
		    ends_with(base, ".strings") || ends_with(base, ".bdf") || ends_with(base, ".fnt") ||
		    ends_with(base, ".elf") ||
		    !strcasecmp(base, "pdex.elf")) {
			if (compile_media_path(c, full, w.rels[i])) {
				free(full);
				return -1;
			}
			free(full);
			continue;
		}
		if (base[0] == '.') {
			free(full);
			continue;
		}
		if (!known_name(w.rels[i])) {
			if (c->skip_unknown) {
				if (!c->quiet)
					printf("Skipping %s\n", w.rels[i]);
				free(full);
				continue;
			}
			if (!c->quiet) {
				if (!noteskip) {
					puts("Unrecognized file types are copied by default. Use the -k or --skip-unknown flag to skip these files instead.");
					noteskip = 1;
				}
				printf("Copying %s\n", w.rels[i]);
			}
		}
		char *to = join2(c->output, w.rels[i]);
		if (copy_file(full, to, c->err, sizeof c->err)) {
			free(to);
			free(full);
			return -1;
		}
		free(to);
		free(full);
	}
	if (!saw_pdxinfo)
		add_build_data(c);
	for (int i = 0; i < w.n; i++)
		free(w.rels[i]);
	free(w.rels);
	return 0;
}

int main(int argc, char **argv)
{
	Comp c;
	memset(&c, 0, sizeof c);
	c.compress = 1;
	const char *env = getenv("PLAYDATE_SDK_PATH");
	c.sdk = env ? xstrdup(env) : NULL;
	const char *libenv = getenv("PLAYDATE_LIB_PATH");
	if (libenv) {
		char *dup = xstrdup(libenv);
		char *p = dup;
		while (p && *p) {
			char *col = strchr(p, ':');
			if (col)
				*col = 0;
			if (*p)
				list_add(&c.libs, p);
			p = col ? col + 1 : NULL;
		}
		free(dup);
	}
	int i = 1;
	for (; i < argc && argv[i][0] == '-'; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "-s") || !strcmp(a, "--strip"))
			c.strip = 1;
		else if (!strcmp(a, "-u") || !strcmp(a, "--no-compress"))
			c.compress = 0;
		else if (!strcmp(a, "-m") || !strcmp(a, "--main"))
			c.as_main = 1;
		else if (!strcmp(a, "-v") || !strcmp(a, "--verbose")) {
			c.verbose = 1;
			c.quiet = 0;
		} else if (!strcmp(a, "-q") || !strcmp(a, "--quiet")) {
			c.quiet = 1;
			c.verbose = 0;
		} else if (!strcmp(a, "-k") || !strcmp(a, "--skip-unknown"))
			c.skip_unknown = 1;
		else if (!strcmp(a, "--check-fonts"))
			c.check_fonts = 1;
		else if (!strcmp(a, "-sdkpath") || !strcmp(a, "--sdkpath")) {
			if (++i >= argc) {
				usage(argv[0]);
				return 1;
			}
			free(c.sdk);
			c.sdk = xstrdup(argv[i]);
		} else if (!strcmp(a, "-I") || !strcmp(a, "--libpath")) {
			if (++i >= argc) {
				usage(argv[0]);
				return 1;
			}
			list_add(&c.libs, argv[i]);
		} else if (!strcmp(a, "--version")) {
			puts("3.1.2");
			return 0;
		} else {
			printf("Unrecognized flag \"%s\"\n\n", a);
			usage(argv[0]);
			return 1;
		}
	}
	if (i >= argc || i < argc - 2) {
		usage(argv[0]);
		return 1;
	}
	c.input = xstrdup(argv[i]);
	if (c.as_main && !ends_with(c.input, ".lua")) {
		puts("lua file expected as input if -m flag is used");
		return 1;
	}
	if (c.as_main)
		c.main_name = xstrdup(base_name(c.input));
	else
		c.main_name = xstrdup("main.lua");
	if (i + 1 < argc) {
		c.output = xstrdup(argv[i + 1]);
		if (!ends_with(c.output, ".pdx")) {
			char *n = malloc(strlen(c.output) + 5);
			sprintf(n, "%s.pdx", c.output);
			free(c.output);
			c.output = n;
		}
	} else if (ends_with(c.input, ".lua")) {
		char *dir = dir_name_dup(c.input);
		if (!c.as_main && !strcmp(base_name(c.input), "main.lua")) {
			c.output = malloc(strlen(dir) + 5);
			sprintf(c.output, "%s.pdx", dir[0] ? dir : ".");
		} else {
			char *stem = strip_ext(base_name(c.input));
			c.output = dir[0] ? join2(dir, stem) : xstrdup(stem);
			char *n = malloc(strlen(c.output) + 5);
			sprintf(n, "%s.pdx", c.output);
			free(c.output);
			c.output = n;
			free(stem);
		}
		free(dir);
		if (c.as_main) {
			/* input is the file; project root is its directory */
			char *dir2 = dir_name_dup(c.input);
			free(c.input);
			c.input = dir2[0] ? dir2 : xstrdup(".");
			if (!dir2[0])
				free(dir2);
		}
	} else {
		c.output = malloc(strlen(c.input) + 5);
		sprintf(c.output, "%s.pdx", c.input);
	}
	if (c.as_main && is_file(argv[i])) {
		char *dir = dir_name_dup(argv[i]);
		free(c.input);
		c.input = dir[0] ? dir : xstrdup(".");
		if (!dir[0])
			free(dir);
	}
	int rc = run(&c);
	if (!rc)
		return 0;
	fprintf(stderr, "error: %s\n", c.err[0] ? c.err : "failed");
	return 1;
}
