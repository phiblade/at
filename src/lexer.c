#include "lexer.h"

#include <stdio.h>
#include <string.h>

bool token_is(Token token, const char *text)
{
    return token.length == strlen(text) && memcmp(token.text, text, token.length) == 0;
}

bool same_name(Token a, Token b)
{
    return a.length == b.length && memcmp(a.text, b.text, a.length) == 0;
}

/* In "visit: (T): Void throws A, B, n: I64" only the last comma
   separates parameters. The enclosing list also allows a trailing comma. */
bool ends_callback_throws(Lexer scan)
{
    Token t;
    do { t = next_token(&scan); } while (t.kind == TOK_NEWLINE);
    return t.kind == ')' || (t.kind == TOK_NAME && next_token(&scan).kind == ':');
}

/* "from" is contextual. Keep dotted imports recognizable during migration. */
bool starts_path_import(Lexer scan)
{
    Token first = next_token(&scan);
    if (first.kind == '*' || first.kind == TOK_NEWLINE) return true;
    while (first.kind == TOK_NAME) {
        Token t = next_token(&scan);
        if (t.kind == TOK_AS) {
            if (next_token(&scan).kind != TOK_NAME) return false;
            t = next_token(&scan);
        }
        if (token_is(t, "from")) return true;
        if (t.kind != ',') break;
        first = next_token(&scan);
        if (first.kind == '*') return true;
        while (first.kind == TOK_NEWLINE) first = next_token(&scan);
    }
    return false;
}

static bool letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

unsigned integer_base(const char *text)
{
    if (*text == '0') {
        switch (text[1]) {
        case 'x': return 16;
        case 'b': return 2;
        case 'o': return 8;
        }
    }
    return 10;
}

/* Shared by quoted strings and byte literals. */
int simple_escape(char c)
{
    switch (c) {
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case '0': return 0;
    case '"': case '\\': return c;
    default: return -1;
    }
}

Token next_token(Lexer *lexer)
{
    const char *s = lexer->cursor;
    s += strspn(s, " \t");
    if (*s == '#')
        s += strcspn(s, "\r\n");
    Token token = {.text = s, .line_start = lexer->line_start, .line = lexer->line};
    if (*s == '\0') {
        token.kind = TOK_END;
    } else if (*s == '\n' || *s == '\r') {
        if (*s++ == '\r' && *s == '\n')
            ++s;
        token.kind = TOK_NEWLINE;
        lexer->line_start = s;
        ++lexer->line;
    } else if (*s == '=' && s[1] == '>') {
        s += 2;
        token.kind = TOK_ARROW;
    } else if (*s == ':' && s[1] == '=') {
        s += 2;
        token.kind = TOK_BIND;
    } else if (*s == '.' && s[1] == '.') {
        s += 2;
        token.kind = TOK_SPREAD;
    } else if ((*s == '<' || *s == '>') && s[1] == *s) {
        token.kind = *s == '<' ? TOK_SHL : TOK_SHR;
        s += 2;
        if (*s == '=') {
            token.kind = TOK_COMPOUND_ASSIGN;
            ++s;
        }
    } else if (s[1] == '=' && strchr("=!<>+-*/%&|^", *s)) {
        switch (*s) {
        case '=': token.kind = TOK_EQ; break;
        case '!': token.kind = TOK_NE; break;
        case '<': token.kind = TOK_LE; break;
        case '>': token.kind = TOK_GE; break;
        default: token.kind = TOK_COMPOUND_ASSIGN; break;
        }
        s += 2;
    } else if (*s == '"' || ((*s == 'b' || *s == 'c') && s[1] == '"')) {
        char prefix = *s;
        s += prefix == '"' ? 1 : 2;
        while (*s && *s != '\n' && *s != '\r' && *s != '"') {
            if (*s == '\\' && s[1] && s[1] != '\n' && s[1] != '\r')
                ++s;
            ++s;
        }
        if (*s == '"') {
            token.kind = prefix == 'b' ? TOK_BYTE : prefix == 'c' ? TOK_RUNE : TOK_TEXT;
            ++s;
        } else {
            token.kind = prefix == 'b' ? TOK_UNTERMINATED_BYTE : prefix == 'c' ? TOK_UNTERMINATED_RUNE : '"';
        }
    } else if (letter(*s)) {
        do { ++s; } while (letter(*s) || digit(*s));
        token.kind = TOK_NAME;
    } else if (integer_base(s) != 10) {
        s += 2;
        /* Keep invalid digits and suffixes with the literal for diagnostics. */
        while (letter(*s) || digit(*s)) ++s;
        token.kind = TOK_INTEGER;
    } else if (digit(*s)) {
        do { ++s; } while (digit(*s));
        token.kind = TOK_INTEGER;
        if (*s == '.' && digit(s[1])) {
            token.kind = TOK_DECIMAL;
            do { ++s; } while (digit(*s));
            if (*s == 'e' || *s == 'E') {
                const char *exp = s + 1;
                if (*exp == '+' || *exp == '-') ++exp;
                if (digit(*exp)) {
                    s = exp;
                    do { ++s; } while (digit(*s));
                }
            }
        }
    } else {
        token.kind = (unsigned char)*s++;
    }
    lexer->cursor = s;
    token.length = (size_t)(s - token.text);
    if (token.kind == TOK_NAME) {
        if (token_is(token, "return"))
            token.kind = TOK_RETURN;
        else if (token_is(token, "throw"))
            token.kind = TOK_THROW;
        else if (token_is(token, "throws"))
            token.kind = TOK_THROWS;
        else if (token_is(token, "panic"))
            token.kind = TOK_PANIC;
        else if (token_is(token, "assert"))
            token.kind = TOK_ASSERT;
        else if (token_is(token, "struct"))
            token.kind = TOK_STRUCT;
        else if (token_is(token, "import"))
            token.kind = TOK_IMPORT;
        else if (token_is(token, "if"))
            token.kind = TOK_IF;
        else if (token_is(token, "unless"))
            token.kind = TOK_UNLESS;
        else if (token_is(token, "is"))
            token.kind = TOK_IS;
        else if (token_is(token, "match"))
            token.kind = TOK_MATCH;
        else if (token_is(token, "else"))
            token.kind = TOK_ELSE;
        else if (token_is(token, "elif"))
            token.kind = TOK_ELIF;
        else if (token_is(token, "break"))
            token.kind = TOK_BREAK;
        else if (token_is(token, "continue"))
            token.kind = TOK_CONTINUE;
        else if (token_is(token, "while"))
            token.kind = TOK_WHILE;
        else if (token_is(token, "do"))
            token.kind = TOK_DO;
        else if (token_is(token, "for"))
            token.kind = TOK_FOR;
        else if (token_is(token, "true"))
            token.kind = TOK_TRUE;
        else if (token_is(token, "false"))
            token.kind = TOK_FALSE;
        else if (token_is(token, "and"))
            token.kind = TOK_AND;
        else if (token_is(token, "or"))
            token.kind = TOK_OR;
        else if (token_is(token, "not"))
            token.kind = TOK_NOT;
        else if (token_is(token, "as"))
            token.kind = TOK_AS;
    }
    return token;
}

static void diagnostic(const char *path, Token where, const char *level, const char *message) {
    size_t column = (size_t)(where.text - where.line_start);
    fprintf(stderr, "%s:%zu:%zu: %s: %s\n", path, where.line, column + 1, level, message);
    fwrite(where.line_start, 1, strcspn(where.line_start, "\r\n"), stderr);
    fputc('\n', stderr);
    for (size_t i = 0; i < column; ++i)
        fputc(where.line_start[i] == '\t' ? '\t' : ' ', stderr);
    fputs("^\n", stderr);
}

void source_error(const char *path, Token where, const char *message) {
    diagnostic(path, where, "error", message);
}

void source_warning(const char *path, Token where, const char *message) {
    diagnostic(path, where, "warning", message);
}
