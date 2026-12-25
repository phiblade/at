#define _POSIX_C_SOURCE 200809L
#include "pat.h"
#include "lexer.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 100, INDENT = 4, CONTINUATION = INDENT };

typedef struct {
    Token token;
    size_t mate;
    bool generic_angle;
} Part;

typedef struct {
    Part *parts;
    size_t count, capacity, indent;
    const char *start, *eol;
    FILE *out;
    const PatOptions *options;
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
    if (p[i].generic_angle) return false;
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
            if ((l->parts[i].generic_angle && (t.kind == '>' || prev.kind == TOK_NAME)) ||
                (l->parts[i - 1].generic_angle && (prev.kind == '<' || t.kind == '('))) {
                len = 0;
            } else if ((t.kind == TOK_SPREAD &&
                        ((prev.kind == TOK_NAME && !token_is(prev, "from")) || prev.kind == '@' || prev.kind == '>')) ||
                       (prev.kind == TOK_SPREAD && i > a + 1 &&
                        (l->parts[i - 2].token.kind == ',' || opening(l->parts[i - 2].token.kind)))) {
                len = 0; /* 'T...' and '..items' */
            } else if (closing(t.kind) || t.kind == ',' || t.kind == ':' || opening(prev.kind)) {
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

/* Only top-level separators are break points. Keep nested items whole. */
static size_t next_item(const Layout *l, size_t a, size_t close, int separator)
{
    bool callback_errors = false;
    for (size_t i = a; i < close; ++i) {
        const Part *p = &l->parts[i];
        if (opening(p->token.kind) || (p->generic_angle && p->token.kind == '<')) i = p->mate;
        else if (p->token.kind == TOK_THROWS) callback_errors = true;
        else if (p->token.kind == separator) {
            if (callback_errors && separator == ',' &&
                !ends_callback_throws((Lexer){p->token.text + 1, p->token.line_start, p->token.line})) continue;
            return i + 1;
        }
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
        /* Avoid breaking a small call in the middle of a long calculation. */
        if (!call || (close + 1 < b && binary(l->parts, close + 1))) continue;
        size_t first = open + 1;
        if (first == close) continue;
        size_t col = span(l, a, first, NULL, base + extra);
        size_t split = 0;
        for (size_t i = next_item(l, first, close, ','); i < close;
             i = next_item(l, i, close, ',')) {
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
            size_t end = next_item(l, i, close, ',');
            if (span(l, i, end, NULL, indent) > WIDTH && wide_struct(l, i, end, indent) == end)
                fits = false;
            i = end;
        }
        if (!fits) continue;
        span(l, a, first, l->out, base + extra);
        size_t row = first;
        for (size_t i = first; i < close;) {
            size_t end = next_item(l, i, close, ',');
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
        size_t end = next_item(l, field, close, ',');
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

/* start < first keeps the declaration prefix on the first row (a union alias).
   tail includes any closing punctuation that stays on the last row. */
static size_t list_rows(const Layout *l, size_t start, size_t first, size_t stop, size_t tail,
                        size_t base, int separator, size_t limit)
{
    size_t count = 0;
    for (size_t i = first; i < stop; i = next_item(l, i, stop, separator)) ++count;
    size_t row = start, col = base;
    if (start == first) {
        newline(l, CONTINUATION);
        col += CONTINUATION;
    }
    for (size_t i = first; i < stop;) {
        size_t next = next_item(l, i, stop, separator);
        size_t end = next == stop ? tail : next;
        if (i != first && (count <= limit || span(l, row, end, NULL, col) > WIDTH)) {
            span(l, row, i, l->out, col);
            newline(l, CONTINUATION);
            row = i;
            col = base + CONTINUATION;
        }
        i = next;
    }
    return span(l, row, tail, l->out, col);
}

/* Break the longer list when either list alone would fit. */
static size_t signature_header(const Layout *l, size_t start, size_t open, size_t arrow,
                               size_t end, size_t base, size_t col, bool *split_arrow)
{
    if (split_arrow) *split_arrow = false;
    const Part *p = l->parts;
    size_t close = p[open].mate;
    size_t errors = close + 1;
    while (errors < arrow && p[errors].token.kind != TOK_THROWS) ++errors;
    if (span(l, start, end, NULL, col) <= WIDTH)
        return span(l, start, end, l->out, col);

    bool params = open + 1 < close, failures = errors + 1 < arrow;
    if (params && failures) {
        bool params_suffice = span(l, close, end, NULL, base) <= WIDTH;
        bool errors_suffice = span(l, start, errors + 1, NULL, col) <= WIDTH;
        if (params_suffice && errors_suffice) {
            params = span(l, open + 1, close, NULL, 0) >= span(l, errors + 1, arrow, NULL, 0);
            failures = !params;
        } else if (params_suffice) failures = false;
        else if (errors_suffice) params = false;
    }
    if (params) {
        span(l, start, open + 1, l->out, col);
        list_rows(l, open + 1, open + 1, close, close, base, ',', l->options->vertical_params);
        newline(l, 0);
        start = close;
        col = base;
    }
    col = span(l, start, failures ? errors + 1 : end, l->out, col);
    if (failures) {
        size_t tail = arrow < end ? arrow : end;
        col = list_rows(l, errors + 1, errors + 1, arrow, tail, base, ',',
                        l->options->vertical_exceptions);
        if (arrow < end) {
            newline(l, 0);
            col = span(l, arrow, end, l->out, base);
            if (split_arrow) *split_arrow = true;
        }
    }
    return col;
}

/* The arrow after an optional result type and throws clause, or end for
   a native declaration or callable type alias. */
static size_t signature_end(const Layout *l, size_t open)
{
    size_t i = l->parts[open].mate + 1;
    for (; i < l->count; ++i) {
        int k = l->parts[i].token.kind;
        if (k != ':' && k != TOK_NAME && k != TOK_THROWS && k != '.' && k != ',' &&
            k != '!' && k != '@' && k != '~' && k != '|' && k != '$' &&
            k != '[' && k != ']') break;
    }
    return i;
}

/* Inline blocks depend on their opening line's indentation. Their following
   statements may be outside the current token range. */
static bool inline_block(const Layout *l, size_t body)
{
    if (body >= l->count) return false;
    size_t line = l->parts[body].token.line;
    for (size_t i = body; i < l->count && l->parts[i].token.line == line; ++i) {
        int k = l->parts[i].token.kind;
        if (k == ':' || k == TOK_ARROW || k == TOK_MATCH) return true;
    }
    return false;
}

static bool signature(const Layout *l, size_t base)
{
    const Part *p = l->parts;
    size_t open = 0;
    while (open < l->count) {
        int kind = p[open].token.kind;
        if (kind == '(' && (!open || p[open - 1].token.kind == TOK_BIND ||
                            (p[open - 1].generic_angle && p[open - 1].token.kind == '>') ||
                            p[open - 1].token.kind == ':' ||
                            (p[open - 1].token.kind == '=' && token_is(p[0].token, "alias"))))
            break;
        if (opening(kind)) open = p[open].mate;
        ++open;
    }
    if (open == l->count) return false;
    size_t after = p[open].mate + 1;
    if (after == l->count || (p[after].token.kind != ':' &&
        p[after].token.kind != TOK_THROWS && p[after].token.kind != TOK_ARROW)) return false;
    size_t arrow = signature_end(l, open);
    if (arrow == l->count) {
        bool native = open == 2 && p[0].token.kind == TOK_NAME && p[1].token.kind == TOK_BIND;
        bool alias = open == 3 && token_is(p[0].token, "alias") && p[2].token.kind == '=';
        if (!native && !alias) return false;
    } else if (p[arrow].token.kind != TOK_ARROW) return false;
    size_t end = arrow + (arrow < l->count);
    if (inline_block(l, end)) {
        Token first = p[0].token, last = p[l->count - 1].token;
        raw(l->out, first.text, last.text + last.length - first.text);
        return true;
    }
    bool split_arrow;
    size_t col = signature_header(l, 0, open, arrow, end, base, base, &split_arrow);
    if (end < l->count) {
        if (split_arrow || span(l, end, l->count, NULL, col + 1) > WIDTH) {
            newline(l, INDENT);
            render(l, end, l->count, base, INDENT);
        } else {
            fputc(' ', l->out);
            span(l, end, l->count, l->out, col + 1);
        }
    }
    return true;
}

/* An embedded lambda shares a statement with its caller. Reflow its
   header in place, keeping the surrounding call and the body byte-for-byte. */
static void embedded_headers(const Layout *l, const char *end)
{
    const char *from = l->start;
    size_t arrows = 0;
    for (size_t i = 0; i < l->count; ++i)
        if (l->parts[i].token.kind == TOK_ARROW) ++arrows;
    for (size_t i = 0; i < l->count; ++i) {
        if (l->parts[i].token.kind != TOK_ARROW || l->parts[i].mate == SIZE_MAX) continue;
        Token arrow = l->parts[i].token;
        if (i + 1 < l->count && l->parts[i + 1].token.line == arrow.line &&
            (arrows > 1 || inline_block(l, i + 1))) continue;
        size_t close = i;
        while (close && l->parts[close - 1].token.kind != ')') --close;
        if (!close) continue;
        size_t open = l->parts[close - 1].mate;
        if (signature_end(l, open) != i) continue;
        Token first = l->parts[open].token;
        if (first.text < from) continue;
        size_t bytes = (size_t)(arrow.text + arrow.length - first.text);
        if (memchr(first.text, '#', bytes)) continue;
        bool blank = false;
        for (size_t j = open + 1; j <= i; ++j)
            if (l->parts[j].token.line > l->parts[j - 1].token.line + 1) blank = true;
        if (blank) continue;
        size_t col = columns(first.line_start, first.text - first.line_start, 0);
        if (first.line == arrow.line && span(l, open, i + 1, NULL, col) <= WIDTH) continue;
        Layout inner = *l;
        inner.start = first.line_start;
        inner.indent = strspn(inner.start, " \t");
        raw(l->out, from, first.text - from);
        signature_header(&inner, open, open, i, i + 1, columns(inner.start, inner.indent, 0), col, NULL);
        from = arrow.text + arrow.length;
    }
    raw(l->out, from, end - from);
}

static bool alias_rhs(const Layout *l)
{
    return l->count > 3 && token_is(l->parts[0].token, "alias") && l->parts[1].token.kind == TOK_NAME &&
           l->parts[2].token.kind == '=' && l->parts[3].token.kind != '(';
}

static bool declaration_list(const Layout *l, size_t base)
{
    const Part *p = l->parts;
    if (p[0].token.kind == TOK_IMPORT) {
        if (l->count >= 4 && p[l->count - 1].token.kind == TOK_TEXT &&
            token_is(p[l->count - 2].token, "from")) {
            size_t from = l->count - 2;
            size_t end = from - (p[from - 1].token.kind == ',');
            if (span(l, 0, l->count, NULL, base) <= WIDTH) {
                span(l, 0, end, l->out, base);
                fputc(' ', l->out);
            } else {
                span(l, 0, 1, l->out, base);
                list_rows(l, 1, 1, end, end, base, ',', l->options->vertical_imports);
                newline(l, 0);
            }
            span(l, from, l->count, l->out, base);
            return true;
        }
        size_t colon = 1;
        while (colon < l->count && p[colon].token.kind != ':') ++colon;
        if (colon + 1 >= l->count) return false;
        if (span(l, 0, l->count, NULL, base) <= WIDTH) {
            span(l, 0, l->count, l->out, base);
        } else {
            span(l, 0, colon + 1, l->out, base);
            list_rows(l, colon + 1, colon + 1, l->count, l->count, base, ',', l->options->vertical_imports);
        }
        return true;
    }
    if (!alias_rhs(l) || next_item(l, 3, l->count, '|') == l->count) return false;
    if (span(l, 0, l->count, NULL, base) <= WIDTH) {
        span(l, 0, l->count, l->out, base);
        return true;
    }
    list_rows(l, 0, 3, l->count, l->count, base, '|', l->options->vertical_alternatives);
    return true;
}

static void statement(const Layout *l, const char *end, bool keep, bool table)
{
    if (keep) {
        embedded_headers(l, end);
        return;
    }
    if (!l->count) { raw(l->out, l->start, end - l->start); return; }
    if (table) {
        table_rows(l, end);
        return;
    }
    const Part *p = l->parts;
    size_t base = columns(l->start, l->indent, 0);
    raw(l->out, l->start, l->indent);
    if (declaration_list(l, base) || signature(l, base)) return;
    int head = p[0].token.kind;
    if (head == TOK_IF || head == TOK_UNLESS || head == TOK_ELSE || head == TOK_ELIF ||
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

/* Leave the next name pending for the caller. A trailing import comma must
   not consume the next declaration, even across blank lines or comments. */
static bool next_import_line(Lexer *scan, size_t indent, bool *grouped)
{
    Lexer look = *scan, before;
    Token next;
    do {
        before = look;
        next = next_token(&look);
    } while (next.kind == TOK_NEWLINE);
    if (next.kind != TOK_NAME || (size_t)(next.text - next.line_start) <= indent) return false;
    if (next.line > scan->line) *grouped = true;
    *scan = before;
    return true;
}

enum { ALIAS_IMPORT, ROOT_IMPORT, RELATIVE_IMPORT };

static int path_group(Token path)
{
    if (path.length >= 5 && !memcmp(path.text + 1, "../", 3)) return 2;
    if (path.length >= 4 && !memcmp(path.text + 1, "./", 2)) return 3;
    static const char *const bundled[] = {"stdio", "stdlib", "string", "errno", "ctype", "math", "text"};
    ++path.text;
    path.length -= 2;
    for (size_t i = 0; i < sizeof bundled / sizeof *bundled; ++i) {
        if (token_is(path, bundled[i])) return 0;
        Token short_name = path;
        if (path.length > 1 && *path.text == 'c') {
            ++short_name.text;
            --short_name.length;
            if (token_is(short_name, bundled[i])) return 0;
        }
    }
    return 1;
}

static int import_group(int first)
{
    if (first == '@') return ALIAS_IMPORT;
    if (first == '.' || first == TOK_SPREAD) return RELATIVE_IMPORT;
    return ROOT_IMPORT;
}

/* A blank line between imports belongs to the formatter. A standalone
   comment is a boundary and stays with the following declaration. */
static Token next_import_candidate(Lexer *scan)
{
    Token t;
    do {
        t = next_token(scan);
        if (memchr(t.line_start, '#', t.text - t.line_start)) break;
    } while (t.kind == TOK_NEWLINE);
    return t;
}

/* Match single-line generic lists before layout inserts comparison spacing.
   Generic suffixes are recognized in the same positions as in compile.c. */
static void mark_generic_angles(Layout *l)
{
    Part *p = l->parts;
    for (size_t i = 1; i + 1 < l->count; ++i) {
        if (p[i].token.kind != '<') continue;
        int before = p[i - 1].token.kind;
        if (before != TOK_BIND && before != TOK_NAME) continue;
        size_t j = i + 1;
        for (; j < l->count && p[j].token.line == p[i].token.line &&
               p[j].token.kind != '<' && p[j].token.kind != '>'; ++j) {
            if (p[j].token.kind == '(' && type_query_name(p[j - 1].token)) j = p[j].mate;
        }
        if (j == l->count || p[j].token.kind != '>') continue;
        int after = j + 1 == l->count ? TOK_END : p[j + 1].token.kind;
        if (before == TOK_BIND && after != '(') continue;
        if (before == TOK_NAME) {
            switch (after) {
            case '(': case ')': case ']': case '}': case ',': case ';': case '=': case TOK_BIND:
            case '+': case '-': case '*': case '/': case '%': case '&': case '|': case '^':
            case '?': case '!': case TOK_EQ: case TOK_NE: case TOK_LE: case TOK_GE:
            case '<': case '>': case TOK_IF: case TOK_UNLESS: case TOK_ELSE:
            case TOK_END:
                break;
            default:
                continue;
            }
        }
        p[i].generic_angle = p[j].generic_angle = true;
        p[i].mate = j;
    }
}

static bool format_layout(const char *path, const char *source, FILE *out, const PatOptions *options)
{
    const char *first_eol = strpbrk(source, "\r\n");
    const char *eol = first_eol && *first_eol == '\r' ?
                      (first_eol[1] == '\n' ? "\r\n" : "\r") : "\n";
    Layout l = {.start = source, .out = out, .eol = eol, .options = options};
    Lexer lexer = {source, source, 1};
    size_t parent = SIZE_MAX;
    bool keep = false, table = false, throws_list = false;
    int last_group = -1;
    for (;;) {
        const char *gap = lexer.cursor;
        Token t = next_token(&lexer);
        if (memchr(gap, '#', t.text - gap)) keep = true;
        if (t.kind == TOK_END || t.kind == TOK_NEWLINE) {
            if (parent != SIZE_MAX && t.kind == TOK_END) {
                source_error(path, l.parts[parent].token, "unclosed delimiter");
                break;
            }
            if (parent == SIZE_MAX && l.count && t.kind == TOK_NEWLINE) {
                Token prev = l.parts[l.count - 1].token;
                if (throws_list && (prev.kind == TOK_THROWS || prev.kind == ',' || prev.kind == '|'))
                    continue;
                if (prev.kind == '|' && alias_rhs(&l)) continue;
                if (throws_list) {
                    Lexer look = lexer;
                    if (next_token(&look).kind == TOK_ARROW) continue;
                }
                if (l.parts[0].token.kind == TOK_IMPORT) {
                    Lexer look = lexer;
                    Token next = next_token(&look);
                    if (prev.kind == TOK_IMPORT || (token_is(next, "from") && next_token(&look).kind == TOK_TEXT))
                        continue;
                    if ((prev.kind == ':' || prev.kind == ',') &&
                        next_import_line(&lexer, l.indent, &keep)) continue;
                }
            }
            if (parent == SIZE_MAX) {
                int group = l.count >= 2 && l.parts[0].token.kind == TOK_IMPORT
                    ? (l.parts[l.count - 1].token.kind == TOK_TEXT ?
                       path_group(l.parts[l.count - 1].token) : import_group(l.parts[1].token.kind)) : -1;
                if (!l.count && !keep && last_group >= 0 && t.kind == TOK_NEWLINE) {
                    Lexer look = lexer;
                    Token next = next_import_candidate(&look);
                    if (next.kind == TOK_IMPORT) {
                        lexer = (Lexer){next.line_start, next.line_start, next.line};
                        l.start = lexer.cursor;
                        continue;
                    }
                }
                if (group >= 0 && last_group >= 0 && group != last_group) fputs(eol, out);
                mark_generic_angles(&l);
                statement(&l, t.text, keep, table);
                if (t.kind == TOK_NEWLINE || l.start != t.text) fputs(eol, out);
                last_group = group;
                l.count = 0;
                l.start = lexer.cursor;
                keep = table = throws_list = false;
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
        if (parent == SIZE_MAX && t.kind == TOK_THROWS) throws_list = true;
        if (t.kind == TOK_ARROW) throws_list = false;
        if (t.kind == ';' || (parent != SIZE_MAX && t.kind == TOK_ARROW)) keep = true;
        if (short_handler(t)) keep = true;
        if (l.count && t.kind == ':' && (l.parts[l.count - 1].token.kind == '?' ||
                                         l.parts[l.count - 1].token.kind == '!')) keep = true;
        if (!l.count) l.indent = (size_t)(t.text - l.start);
        l.parts[l.count] = (Part){.token = t, .mate = parent};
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

/* Move whole entries while leaving their delimiters and whitespace in place. */
typedef struct {
    const char *start, *end, *key, *key_end;
    int group;
} SortItem;

typedef struct {
    SortItem *items;
    size_t count, capacity;
} SortList;

static bool append_item(SortList *list, SortItem item)
{
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 8;
        SortItem *items = realloc(list->items, capacity * sizeof *items);
        if (!items) return false;
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = item;
    return true;
}

static int compare_items(const void *left, const void *right)
{
    const SortItem *a = left, *b = right;
    if (a->group != b->group) return a->group - b->group;
    const char *x = a->key, *y = b->key;
    int case_order = 0;
    for (;;) {
        while (x < a->key_end && isspace((unsigned char)*x)) ++x;
        while (y < b->key_end && isspace((unsigned char)*y)) ++y;
        if (x == a->key_end || y == b->key_end) break;
        unsigned char cx = (unsigned char)*x++, cy = (unsigned char)*y++;
        int order = tolower(cx) - tolower(cy);
        if (order) return order;
        if (!case_order) case_order = cx - cy;
    }
    if (x < a->key_end) return 1;
    if (y < b->key_end) return -1;
    if (case_order) return case_order;
    return (a->start > b->start) - (a->start < b->start);
}

static bool sort_items(const SortList *list, const char *source, char **formatted)
{
    size_t i = 1;
    while (i < list->count && compare_items(&list->items[i - 1], &list->items[i]) <= 0) ++i;
    if (i >= list->count) return true;
    if (!*formatted) {
        *formatted = malloc(strlen(source) + 1);
        if (!*formatted) return false;
        strcpy(*formatted, source);
    }

    const char *first = list->items[0].start;
    char *dest = *formatted + (first - source);
    size_t length = (size_t)(list->items[list->count - 1].end - first);
    char *input = malloc(length);
    SortItem *sorted = malloc(list->count * sizeof *sorted);
    if (sorted && input) {
        /* An import's selected names may already have moved within the entry. */
        memcpy(input, dest, length);
        memcpy(sorted, list->items, list->count * sizeof *sorted);
        qsort(sorted, list->count, sizeof *sorted, compare_items);
        for (i = 0; i < list->count; ++i) {
            if (i) {
                const char *separator = list->items[i - 1].end;
                size_t gap = (size_t)(list->items[i].start - separator);
                memcpy(dest, input + (separator - first), gap);
                dest += gap;
            }
            size_t n = (size_t)(sorted[i].end - sorted[i].start);
            memcpy(dest, input + (sorted[i].start - first), n);
            dest += n;
        }
    }
    bool ok = sorted && input;
    free(sorted);
    free(input);
    return ok;
}

/* Sort before layout so compact and packed signatures measure the same order,
   even in embedded lambdas whose surrounding whitespace must be preserved. */
static bool order_throws(Lexer scan, const char *source, char **formatted)
{
    SortList list = {0};
    bool ok = true;
    const char *begin = scan.cursor;
    Token t;
    do {
        do { t = next_token(&scan); } while (t.kind == TOK_NEWLINE);
        const char *start = t.text;
        const char *end;
        if (t.kind == '$') t = next_token(&scan);
        for (;;) {
            if (t.kind != TOK_NAME) goto done;
            end = scan.cursor;
            t = next_token(&scan);
            if (t.kind != '.' && t.kind != '|') break;
            bool allow_newline = t.kind == '|';
            do { t = next_token(&scan); } while (allow_newline && t.kind == TOK_NEWLINE);
            if (allow_newline && t.kind == '$') t = next_token(&scan);
        }
        const char *key_end = end;
        bool panic = t.kind == '!';
        if (panic) {
            end = scan.cursor;
            t = next_token(&scan);
        }
        if (!append_item(&list, (SortItem){start, end, start, key_end, !panic})) {
            ok = false;
            goto done;
        }
    } while (t.kind == ',' && !ends_callback_throws(scan));
    if (!memchr(begin, '#', t.text - begin)) ok = sort_items(&list, source, formatted);
done:
    free(list.items);
    return ok;
}

static bool order_imports(Lexer *lexer, Token keyword, size_t indent, bool pinned,
                          const char *source, char **formatted)
{
    SortList modules = {0}, names = {0};
    Lexer scan = *lexer;
    bool ok = true;
    for (;;) {
        if (starts_path_import(scan)) {
            names.count = 0;
            Token part = next_token(&scan);
            bool grouped = false;
            while (part.kind == TOK_NEWLINE) part = next_token(&scan);
            while (part.kind == TOK_NAME || part.kind == '*') {
                const char *end = scan.cursor;
                Token next = next_token(&scan);
                if (token_is(part, "from") && next.kind == TOK_TEXT) {
                    part = next;
                    break;
                }
                if (next.kind == TOK_AS) {
                    if (next_token(&scan).kind != TOK_NAME) goto finish;
                    end = scan.cursor;
                    next = next_token(&scan);
                }
                if (part.kind != '*' && !append_item(&names, (SortItem){
                    part.text, end, part.text, part.text + part.length, 0})) {
                    ok = false;
                    goto finish;
                }
                if (next.kind == ',') next = next_token(&scan);
                if (next.kind == TOK_NEWLINE) {
                    next = next_token(&scan);
                    if (next.kind == TOK_NEWLINE) grouped = true;
                    while (next.kind == TOK_NEWLINE) next = next_token(&scan);
                }
                part = next;
            }
            if (part.kind != TOK_TEXT) break;
            Token end = next_token(&scan);
            if (end.kind != TOK_NEWLINE && end.kind != TOK_END) break;
            SortItem module = {keyword.line_start, end.text, part.text + 1,
                               part.text + part.length - 1, path_group(part)};
            if (!grouped && !memchr(module.start, '#', module.end - module.start))
                ok = sort_items(&names, source, formatted);
            if (!ok || !append_item(&modules, module)) { ok = false; break; }
            *lexer = scan;
            if (pinned || end.kind == TOK_END) break;
            keyword = next_import_candidate(&scan);
            if (keyword.kind != TOK_IMPORT || (size_t)(keyword.text - keyword.line_start) != indent) break;
            continue;
        }
        Token first = next_token(&scan);
        int group = import_group(first.kind);
        Token name = first;
        if (group == ALIAS_IMPORT) name = next_token(&scan);
        while (group == RELATIVE_IMPORT && (name.kind == '.' || name.kind == TOK_SPREAD)) name = next_token(&scan);
        if (name.kind != TOK_NAME) break;
        const char *path_end = scan.cursor;
        Token t = next_token(&scan);
        while (t.kind == '.') {
            if (next_token(&scan).kind != TOK_NAME) goto finish;
            path_end = scan.cursor;
            t = next_token(&scan);
        }
        names.count = 0;
        bool grouped = false;
        if (t.kind == TOK_AS) {
            if (next_token(&scan).kind != TOK_NAME) break;
            t = next_token(&scan);
        } else if (t.kind == ':') {
            t = next_token(&scan);
            if (t.kind == TOK_NEWLINE && next_import_line(&scan, indent, &grouped)) t = next_token(&scan);
            if (t.kind != TOK_NAME) break;
            do {
                Token member = t;
                const char *end = scan.cursor;
                t = next_token(&scan);
                if (t.kind == TOK_AS) {
                    if (next_token(&scan).kind != TOK_NAME) goto finish;
                    end = scan.cursor;
                    t = next_token(&scan);
                }
                SortItem item = {member.text, end, member.text, member.text + member.length, 0};
                if (!append_item(&names, item)) { ok = false; goto finish; }
                if (t.kind != ',') break;
                t = next_token(&scan);
                if (t.kind == TOK_NEWLINE && next_import_line(&scan, indent, &grouped)) t = next_token(&scan);
            } while (t.kind == TOK_NAME);
        }
        if (t.kind != TOK_NEWLINE && t.kind != TOK_END) break;
        SortItem module = {keyword.line_start, t.text, name.text, path_end, group};
        if (!grouped && !memchr(module.start, '#', module.end - module.start))
            ok = sort_items(&names, source, formatted);
        if (!ok || !append_item(&modules, module)) { ok = false; break; }
        *lexer = scan;
        if (pinned || t.kind == TOK_END) break;
        keyword = next_import_candidate(&scan);
        if (keyword.kind != TOK_IMPORT || (size_t)(keyword.text - keyword.line_start) != indent) break;
    }
finish:
    if (ok) ok = sort_items(&modules, source, formatted);
    free(modules.items);
    free(names.items);
    return ok;
}

/* An inline label is always a single arm. An indented wildcard may have a
   cleanup sibling, so look past its body before moving it beside the call. */
static bool handler_label(Lexer *scan, Token suffix, Token *label)
{
    Token t = next_token(scan);
    if (t.kind == ':') {
        t = next_token(scan);
        if (t.kind == TOK_NEWLINE) t = next_token(scan);
    } else if (!short_handler(suffix)) return false;
    if ((t.kind != '*' && !token_is(t, "_")) || next_token(scan).kind != ':') return false;
    *label = t;
    if (t.line == suffix.line) return true;
    if (memchr(suffix.text, '#', t.text - suffix.text)) return false;
    ptrdiff_t indent = t.text - t.line_start;
    Lexer look = *scan;
    for (;;) {
        while (t.kind != TOK_NEWLINE && t.kind != TOK_END) t = next_token(&look);
        if (t.kind == TOK_END) return true;
        do { t = next_token(&look); } while (t.kind == TOK_NEWLINE);
        if (t.kind == TOK_END || t.text - t.line_start < indent) return true;
        if (t.text - t.line_start == indent) return false;
    }
}

/* Compact handlers before layout, including in lines that otherwise keep
   their original spacing. Track the indentation removed by enclosing arms. */
static bool compact_handlers(const char *source, char **result)
{
    Lexer scan = {source, source, 1};
    Token prev = {0};
    const char *from = source;
    size_t length, depth = 0;
    size_t count = 0, drop = 0;
    enum { MAX_NESTING = 256 };
    struct { size_t indent, delta; } arms[MAX_NESTING];
    bool subject[MAX_NESTING] = {false};
    FILE *out = NULL;
    for (;;) {
        Token t = next_token(&scan);
        if (t.kind == TOK_END) break;
        if (count && prev.kind == TOK_NEWLINE) {
            size_t indent = strspn(t.line_start, " \t");
            if (t.kind != TOK_NEWLINE)
                while (count && indent <= arms[count - 1].indent) drop -= arms[--count].delta;
            if (drop && indent >= drop) {
                raw(out, from, t.line_start - from);
                from = t.line_start + drop;
            }
        }
        /* In 'match read()?:' the colon introduces match arms. The call
           arguments can themselves contain nested match expressions. */
        if (opening(t.kind)) ++depth;
        if (closing(t.kind) && depth) --depth;
        Token close = prev;
        prev = t;
        if (depth >= MAX_NESTING) continue;
        if (t.kind == TOK_MATCH) subject[depth] = true;
        if (t.kind == ':' || (t.kind == TOK_NEWLINE && !depth)) subject[depth] = false;
        if (close.kind != ')' || (t.kind != '?' && t.kind != '!') || subject[depth])
            continue;
        Lexer look = scan;
        Token label;
        if (!handler_label(&look, t, &label)) continue;
        if (label.line != t.line) {
            size_t base = strspn(t.line_start, " \t");
            size_t indent = label.text - label.line_start;
            if (indent <= base || count == MAX_NESTING) continue;
            arms[count].indent = indent;
            arms[count++].delta = indent - base;
            drop += indent - base;
        }
        if (!out && !(out = open_memstream(result, &length))) return false;
        raw(out, from, close.text + close.length - from);
        fprintf(out, " %c%c:", t.kind, *label.text);
        scan = look;
        from = scan.cursor + strspn(scan.cursor, " \t");
        if (*from && *from != '\r' && *from != '\n') fputc(' ', out);
    }
    if (!out) return true;
    fputs(from, out);
    return fclose(out) == 0;
}

bool pat_format(const char *path, const char *source, FILE *out, const PatOptions *options)
{
    char *ordered = NULL;
    if (strstr(source, "throws") || strstr(source, "import")) {
        Lexer lexer = {source, source, 1};
        size_t top = SIZE_MAX;
        bool comment_above = false;
        for (Token t = next_token(&lexer); t.kind != TOK_END; t = next_token(&lexer)) {
            if (t.kind == TOK_NEWLINE) {
                comment_above = t.line_start[strspn(t.line_start, " \t")] == '#';
                continue;
            }
            size_t indent = (size_t)(t.text - t.line_start);
            if (top == SIZE_MAX) top = indent;
            if ((t.kind == TOK_THROWS && !order_throws(lexer, source, &ordered)) ||
                (t.kind == TOK_IMPORT && indent == top &&
                 !order_imports(&lexer, t, indent, comment_above, source, &ordered))) {
                perror("pat");
                free(ordered);
                return false;
            }
            comment_above = false;
        }
    }
    const char *input = ordered ? ordered : source;
    char *compact = NULL;
    bool ok = (!strpbrk(input, "?!") || compact_handlers(input, &compact)) &&
              format_layout(path, compact ? compact : input, out, options);
    free(compact);
    free(ordered);
    return ok;
}
