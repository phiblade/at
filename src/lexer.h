#ifndef AT_LEXER_H
#define AT_LEXER_H

#include <stdbool.h>
#include <stddef.h>

/* Punctuation tokens use their ASCII character as their kind. */
enum { TOK_END = 256, TOK_NEWLINE, TOK_INTEGER, TOK_DECIMAL, TOK_NAME, TOK_FUNCTION, TOK_STRUCT, TOK_BIND, TOK_IMPORT, TOK_AS, TOK_SPREAD,
       TOK_IF, TOK_ELSE, TOK_WHILE, TOK_DO, TOK_FOR, TOK_TRUE, TOK_FALSE, TOK_EQ, TOK_NE, TOK_LE, TOK_GE, TOK_AND, TOK_OR, TOK_NOT,
       TOK_COMPOUND_ASSIGN, TOK_POINTER_STORE, TOK_POINTER_FIELD, TOK_ARROW, TOK_MATCH, TOK_IS, TOK_TEXT,
       TOK_BYTE, TOK_UNTERMINATED_BYTE };

typedef struct {
    int kind;
    const char *text;
    size_t length;
    const char *line_start;
    size_t line;
} Token;

typedef struct {
    const char *cursor;
    const char *line_start;
    size_t line;
} Lexer;

Token next_token(Lexer *lexer);
int simple_escape(char c);
bool token_is(Token token, const char *text);
bool same_name(Token a, Token b);
void source_error(const char *path, Token where, const char *message);
void source_warning(const char *path, Token where, const char *message);

#endif
