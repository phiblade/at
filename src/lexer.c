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

static bool letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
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
    } else if (letter(*s)) {
        do { ++s; } while (letter(*s) || digit(*s));
        token.kind = TOK_NAME;
    } else if (digit(*s)) {
        do { ++s; } while (digit(*s));
        token.kind = TOK_INTEGER;
    } else {
        token.kind = (unsigned char)*s++;
    }
    lexer->cursor = s;
    token.length = (size_t)(s - token.text);
    if (token.kind == TOK_NAME && token_is(token, "function"))
        token.kind = TOK_FUNCTION;
    return token;
}

void source_error(const char *path, Token where, const char *message)
{
    size_t column = (size_t)(where.text - where.line_start);
    fprintf(stderr, "%s:%zu:%zu: error: %s\n", path, where.line, column + 1, message);
    fwrite(where.line_start, 1, strcspn(where.line_start, "\r\n"), stderr);
    fputc('\n', stderr);
    for (size_t i = 0; i < column; ++i)
        fputc(where.line_start[i] == '\t' ? '\t' : ' ', stderr);
    fputs("^\n", stderr);
}
