#include "pat.h"
#include "lexer.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 100, INDENT = 4 };

typedef struct {
    Token token;
    size_t mate;
} Part;

typedef struct {
    Part *parts;
    size_t count, capacity, indent;
    const char *start, *eol;
    FILE *out;
} Layout;

static bool opening(int k) { return k == '(' || k == '[' || k == '{'; }
static bool closing(int k) { return k == ')' || k == ']' || k == '}'; }

static bool paired(int a, int b)
{
    return (a == '(' && b == ')') || (a == '[' && b == ']') || (a == '{' && b == '}');
}

static void raw(FILE *out, const char *s, size_t n)
{
    if (out) fwrite(s, 1, n, out);
}

static size_t columns(const char *s, size_t n, size_t col)
{
    for (size_t i = 0; i < n; ++i) {
        if (s[i] == '\t') col += INDENT - col % INDENT;
        else if (((unsigned char)s[i] & 0xc0) != 0x80) ++col;
    }
    return col;
}

static void spaces(FILE *out, size_t n)
{
    while (n--) fputc(' ', out);
}

static bool binary(const Part *p, size_t i)
{
    int k = p[i].token.kind;
    switch (k) {
    case TOK_BIND: case TOK_ARROW: case TOK_EQ: case TOK_NE: case TOK_LE: case TOK_GE:
    case TOK_SHL: case TOK_SHR: case TOK_COMPOUND_ASSIGN:
    case '=': case '*': case '/': case '%': case '<': case '>': case '^': case '|':
        return true;
    case '+': case '-': case '&': {
        if (!i) return false;
        Token prev = p[i - 1].token;
        if (prev.kind == TOK_NAME)
            return !token_is(prev, "from") && !token_is(prev, "to") && !token_is(prev, "by");
        return closing(prev.kind) || prev.kind == TOK_INTEGER || prev.kind == TOK_DECIMAL ||
               prev.kind == TOK_BYTE || prev.kind == TOK_RUNE || prev.kind == TOK_TRUE ||
               prev.kind == TOK_FALSE || prev.kind == '?';
    }
    default: return false;
    }
}

static size_t span(const Layout *l, size_t a, size_t b, FILE *out, size_t col)
{
    for (size_t i = a; i < b; ++i) {
        Token t = l->parts[i].token;
        if (i > a) {
            Token prev = l->parts[i - 1].token;
            const char *gap = prev.text + prev.length;
            size_t len = (size_t)(t.text - gap);
            if (closing(t.kind) || t.kind == ',' || t.kind == ':' || opening(prev.kind)) {
                len = 0;
            } else if (prev.kind == ',' || prev.kind == ':' || binary(l->parts, i) ||
                       binary(l->parts, i - 1) || prev.line != t.line) {
                gap = " ";
                len = 1;
            }
            raw(out, gap, len);
            col = columns(gap, len, col);
        }
        raw(out, t.text, t.length);
        col = columns(t.text, t.length, col);
    }
    return col;
}

static void newline(const Layout *l, size_t extra)
{
    fputs(l->eol, l->out);
    raw(l->out, l->start, l->indent);
    spaces(l->out, extra);
}

/* Only commas belonging to this list are break points. Keep nested arguments whole. */
static size_t next_argument(const Layout *l, size_t a, size_t close)
{
    for (size_t i = a; i < close; ++i) {
        if (opening(l->parts[i].token.kind)) i = l->parts[i].mate;
        else if (l->parts[i].token.kind == ',') return i + 1;
    }
    return close;
}

static void render(const Layout *l, size_t a, size_t b, size_t base, size_t extra);

/* Count any closing punctuation that stays on the same line as a compact literal. */
static size_t struct_suffix(const Layout *l, size_t close, size_t end)
{
    size_t i = close + 1;
    while (i < end) {
        int kind = l->parts[i].token.kind;
        if (!closing(kind) && kind != '?' && kind != '!' && kind != ',') break;
        ++i;
        if (kind == ',') break;
    }
    return i;
}

static size_t wide_struct(const Layout *l, size_t a, size_t b, size_t col)
{
    for (size_t i = a; i < b; ++i) {
        if (l->parts[i].token.kind != '{') continue;
        size_t close = l->parts[i].mate;
        if (close == i + 1) continue;
        if (span(l, a, i + 1, NULL, col) > WIDTH) break;
        if (span(l, a, struct_suffix(l, close, b), NULL, col) > WIDTH) return i;
        i = close;
    }
    return b;
}

static bool wrap_list(const Layout *l, size_t a, size_t b, size_t base, size_t extra)
{
    for (size_t open = a; open < b; ++open) {
        if (l->parts[open].token.kind != '(' || open == a) continue;
        Token before = l->parts[open - 1].token;
        bool call = (before.kind == TOK_NAME || before.kind == ')' || before.kind == ']') &&
                    before.text + before.length == l->parts[open].token.text;
        size_t close = l->parts[open].mate;
        int after = close + 1 < b ? l->parts[close + 1].token.kind : TOK_END;
        bool params = before.kind == TOK_BIND && (after == TOK_ARROW || after == ':');
        if (!call && !params) continue;
        /* Avoid breaking a small call in the middle of a long calculation. */
        if (!params && close + 1 < b && binary(l->parts, close + 1)) continue;
        size_t first = open + 1;
        if (first == close) continue;
        size_t col = span(l, a, first, NULL, base + extra);
        size_t split = 0;
        for (size_t i = next_argument(l, first, close); i < close;
             i = next_argument(l, i, close)) {
            if (span(l, a, i, NULL, base + extra) > WIDTH) break;
            if (span(l, i, b, NULL, col) <= WIDTH) {
                split = i;
                if (l->parts[i].token.line != l->parts[i - 1].token.line) break;
            }
        }
        if (split) {
            span(l, a, split, l->out, base + extra);
            newline(l, col - base);
            span(l, split, b, l->out, col);
            return true;
        }
        size_t indent = base + extra + INDENT;
        if (col > WIDTH || span(l, close, b, NULL, base + extra) > WIDTH) continue;
        bool fits = true;
        for (size_t i = first; i < close;) {
            size_t end = next_argument(l, i, close);
            if (span(l, i, end, NULL, indent) > WIDTH && wide_struct(l, i, end, indent) == end)
                fits = false;
            i = end;
        }
        if (!fits) continue;
        span(l, a, first, l->out, base + extra);
        size_t row = first;
        for (size_t i = first; i < close;) {
            size_t end = next_argument(l, i, close);
            if (row != i && span(l, row, end, NULL, indent) > WIDTH) {
                newline(l, extra + INDENT);
                render(l, row, i, base, extra + INDENT);
                row = i;
            }
            i = end;
        }
        newline(l, extra + INDENT);
        render(l, row, close, base, extra + INDENT);
        newline(l, extra);
        span(l, close, b, l->out, base + extra);
        return true;
    }
    return false;
}

static void struct_fields(const Layout *l, size_t open, size_t base, size_t extra)
{
    size_t close = l->parts[open].mate;
    for (size_t field = open + 1; field < close;) {
        size_t end = next_argument(l, field, close);
        newline(l, extra + INDENT);
        render(l, field, end, base, extra + INDENT);
        field = end;
    }
    newline(l, extra);
}

static void render(const Layout *l, size_t a, size_t b, size_t base, size_t extra)
{
    if (span(l, a, b, NULL, base + extra) > WIDTH) {
        size_t open = wide_struct(l, a, b, base + extra);
        if (open != b) {
            span(l, a, open + 1, l->out, base + extra);
            struct_fields(l, open, base, extra);
            render(l, l->parts[open].mate, b, base, extra);
            return;
        }
        if (wrap_list(l, a, b, base, extra)) return;
        Token first = l->parts[a].token, last = l->parts[b - 1].token;
        if (first.line != last.line) {
            raw(l->out, first.text, last.text + last.length - first.text);
            return;
        }
    }
    span(l, a, b, l->out, base + extra);
}

/* Keep the author's array rows. A struct occupying a row can wrap independently. */
static void table_rows(const Layout *l, const char *end)
{
    const Part *p = l->parts;
    const char *from = l->start;
    for (size_t i = 1; i < l->count; ++i) {
        Part prev = p[i - 1];
        if (prev.token.line == p[i].token.line) continue;
        if (prev.token.kind != '[' && !(prev.token.kind == ',' && prev.mate != SIZE_MAX &&
                                        p[prev.mate].token.kind == '[')) continue;
        size_t open = i;
        while (open < l->count && (p[open].token.kind == TOK_NAME || p[open].token.kind == '.'))
            ++open;
        if (open == l->count || p[open].token.kind != '{') continue;
        size_t close = p[open].mate, stop = close + 1;
        while (stop < l->count && p[stop].token.line == p[close].token.line) ++stop;
        if (stop > struct_suffix(l, close, stop)) continue;
        Token first = p[i].token, last = p[stop - 1].token;
        raw(l->out, from, first.text - from);
        Layout row = *l;
        row.start = first.line_start;
        row.indent = (size_t)(first.text - row.start);
        render(&row, i, stop, columns(row.start, row.indent, 0), 0);
        from = last.text + last.length;
        i = stop - 1;
    }
    raw(l->out, from, end - from);
}

static void statement(const Layout *l, const char *end, bool keep, bool table)
{
    if (!l->count || keep) {
        raw(l->out, l->start, end - l->start);
        return;
    }
    if (table) {
        table_rows(l, end);
        return;
    }
    const Part *p = l->parts;
    size_t base = columns(l->start, l->indent, 0);
    raw(l->out, l->start, l->indent);
    int head = p[0].token.kind;
    if (head == TOK_IF || head == TOK_UNLESS || head == TOK_ELSE ||
        head == TOK_WHILE || head == TOK_FOR) {
        for (size_t i = 1; i + 1 < l->count; ++i) {
            if (opening(p[i].token.kind)) i = p[i].mate;
            else if (p[i].token.kind == ':') {
                bool simple = true;
                for (size_t j = i + 1; j < l->count; ++j)
                    if (p[j].token.kind == ':' || p[j].token.kind == TOK_ARROW) simple = false;
                if (!simple) break;
                render(l, 0, i + 1, base, 0);
                newline(l, INDENT);
                render(l, i + 1, l->count, base, INDENT);
                return;
            }
        }
    }
    render(l, 0, l->count, base, 0);
}

bool pat_format(const char *path, const char *source, FILE *out)
{
    const char *first_eol = strpbrk(source, "\r\n");
    const char *eol = first_eol && *first_eol == '\r' ?
                      (first_eol[1] == '\n' ? "\r\n" : "\r") : "\n";
    Layout l = {.start = source, .out = out, .eol = eol};
    Lexer lexer = {source, source, 1};
    size_t parent = SIZE_MAX;
    bool keep = false, table = false;
    for (;;) {
        const char *gap = lexer.cursor;
        Token t = next_token(&lexer);
        if (memchr(gap, '#', t.text - gap)) keep = true;
        if (t.kind == TOK_END || t.kind == TOK_NEWLINE) {
            if (parent != SIZE_MAX && t.kind == TOK_END) {
                source_error(path, l.parts[parent].token, "unclosed delimiter");
                break;
            }
            if (parent == SIZE_MAX) {
                statement(&l, t.text, keep, table);
                if (t.kind == TOK_NEWLINE || l.start != t.text) fputs(eol, out);
                l.count = 0;
                l.start = lexer.cursor;
                keep = table = false;
            } else {
                int prev = l.parts[l.count - 1].token.kind;
                /* Preserve blocks, comments and deliberately separated groups. */
                Lexer look = lexer;
                int next = next_token(&look).kind;
                int open = l.parts[parent].token.kind;
                if (open == '[') table = true;
                if ((prev != open && prev != ',' && !paired(open, next)) || next == TOK_NEWLINE)
                    keep = true;
            }
            if (t.kind == TOK_END) {
                free(l.parts);
                return !ferror(out);
            }
            continue;
        }
        if (t.kind == '"' || t.kind == TOK_UNTERMINATED_BYTE || t.kind == TOK_UNTERMINATED_RUNE) {
            source_error(path, t, "unterminated literal");
            break;
        }
        if (l.count == l.capacity) {
            size_t cap = l.capacity ? l.capacity * 2 : 64;
            Part *parts = realloc(l.parts, cap * sizeof *parts);
            if (!parts) {
                perror("pat");
                break;
            }
            l.parts = parts;
            l.capacity = cap;
        }
        if (t.kind == ';' || (parent != SIZE_MAX && t.kind == TOK_ARROW)) keep = true;
        if (l.count && t.kind == ':' && (l.parts[l.count - 1].token.kind == '?' ||
                                         l.parts[l.count - 1].token.kind == '!')) keep = true;
        if (!l.count) l.indent = (size_t)(t.text - l.start);
        l.parts[l.count] = (Part){t, parent};
        if (opening(t.kind)) parent = l.count;
        if (closing(t.kind)) {
            if (parent == SIZE_MAX || !paired(l.parts[parent].token.kind, t.kind)) {
                source_error(path, t, "unmatched closing delimiter");
                break;
            }
            size_t outer = l.parts[parent].mate;
            l.parts[parent].mate = l.count;
            parent = outer;
        }
        ++l.count;
    }
    free(l.parts);
    return false;
}
