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
    } else if (*s == '=' && s[1] == '>') {
        s += 2;
        token.kind = TOK_ARROW;
    } else if (*s == ':' && s[1] == '=') {
        s += 2;
        token.kind = TOK_BIND;
    } else if (*s == '.' && s[1] == '.') {
        s += 2;
        token.kind = TOK_SPREAD;
    } else if (*s == '@' && s[1] == '.') {
        s += 2;
        token.kind = TOK_POINTER_FIELD;
    } else if (s[1] == '=' && strchr("=!<>+-*/%@", *s)) {
        switch (*s) {
        case '=': token.kind = TOK_EQ; break;
        case '!': token.kind = TOK_NE; break;
        case '<': token.kind = TOK_LE; break;
        case '>': token.kind = TOK_GE; break;
        case '@': token.kind = TOK_POINTER_STORE; break;
        default: token.kind = TOK_COMPOUND_ASSIGN; break;
        }
        s += 2;
    } else if (*s == '"') {
        ++s;
        while (*s && *s != '\n' && *s != '\r' && *s != '"') {
            if (*s == '\\' && s[1] && s[1] != '\n' && s[1] != '\r')
                ++s;
            ++s;
        }
        token.kind = *s == '"' ? TOK_TEXT : '"';
        if (*s == '"')
            ++s;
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
    if (token.kind == TOK_NAME) {
        if (token_is(token, "function"))
            token.kind = TOK_FUNCTION;
        else if (token_is(token, "struct"))
            token.kind = TOK_STRUCT;
        else if (token_is(token, "import"))
            token.kind = TOK_IMPORT;
        else if (token_is(token, "if"))
            token.kind = TOK_IF;
        else if (token_is(token, "is"))
            token.kind = TOK_IS;
        else if (token_is(token, "match"))
            token.kind = TOK_MATCH;
        else if (token_is(token, "else"))
            token.kind = TOK_ELSE;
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
