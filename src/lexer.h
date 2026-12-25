#ifndef AT_LEXER_H
#define AT_LEXER_H

#include <stdbool.h>
#include <stddef.h>

/* Punctuation tokens use their ASCII character as their kind. */
enum { TOK_END = 256, TOK_NEWLINE, TOK_INTEGER, TOK_DECIMAL, TOK_NAME, TOK_RETURN, TOK_THROW, TOK_THROWS, TOK_PANIC, TOK_ASSERT, TOK_STRUCT, TOK_BIND, TOK_IMPORT, TOK_AS, TOK_SPREAD,
       TOK_IF, TOK_UNLESS, TOK_ELSE, TOK_ELIF, TOK_WHILE, TOK_DO, TOK_FOR, TOK_BREAK, TOK_CONTINUE, TOK_TRUE, TOK_FALSE, TOK_EQ, TOK_NE, TOK_LE, TOK_GE, TOK_AND, TOK_OR, TOK_NOT,
       TOK_SHL, TOK_SHR, TOK_COMPOUND_ASSIGN, TOK_ARROW, TOK_MATCH, TOK_IS, TOK_TEXT,
       TOK_BYTE, TOK_RUNE, TOK_UNTERMINATED_BYTE, TOK_UNTERMINATED_RUNE };

typedef struct {
    int kind;
    const char *text;
    size_t length;
    const char *line_start;
    size_t line;
} Token;

static inline bool shift_operator(Token op)
{
    return op.kind == TOK_SHL || op.kind == TOK_SHR ||
           (op.kind == TOK_COMPOUND_ASSIGN && op.length == 3);
}

/* The label and colon must touch the suffix. In particular, a following
   multiplication operator still belongs to the surrounding expression. */
static inline bool short_handler(Token suffix)
{
    const char *s = suffix.text;
    return (suffix.kind == '?' || suffix.kind == '!') &&
           (s[1] == '*' || s[1] == '_') && s[2] == ':' && s[3] != '=';
}

typedef struct {
    const char *cursor;
    const char *line_start;
    size_t line;
} Lexer;

Token next_token(Lexer *lexer);
bool ends_callback_throws(Lexer after_comma);
bool starts_path_import(Lexer after_import);
unsigned integer_base(const char *text);
int simple_escape(char c);
bool token_is(Token token, const char *text);
bool same_name(Token a, Token b);

static inline bool type_query_name(Token t)
{
    return token_is(t, "typeof") || token_is(t, "paramsof");
}
void source_error(const char *path, Token where, const char *message);
void source_warning(const char *path, Token where, const char *message);

#endif
