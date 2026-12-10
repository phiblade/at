#include "program.h"
#include <inttypes.h>

/* Emit bytes instead of passing At escape sequences through to the C frontend. */
void emit_text(FILE *out, Token text)
{
    fputs("u8\"", out);
    size_t quotes = text.kind == TOK_TEXT ? 1 : 0; /* nameof supplies an identifier. */
    for (size_t i = quotes; i < text.length - quotes; ++i) {
        unsigned char c = (unsigned char)text.text[i];
        if (c == '\\')
            c = (unsigned char)simple_escape(text.text[++i]);
        if (c < 32 || c > 126 || c == '"' || c == '\\' || c == '?')
            fprintf(out, "\\%03o", c);
        else
            fputc(c, out);
    }
    fputc('"', out);
}

void emit_integer(FILE *out, int64_t value)
{
    if (value == INT64_MIN)
        fputs("INT64_MIN", out);
    else if (value < 0)
        fprintf(out, "(-INT64_C(%" PRId64 "))", -value);
    else
        fprintf(out, "INT64_C(%" PRId64 ")", value);
}

void emit_member_text(FILE *out, const RangeEntry *entry)
{
    fprintf(out, "at_text_%zu_", entry->table->id);
    fwrite(entry->name.text, 1, entry->name.length, out);
}

void emit_table_initializer(FILE *out, const RangeTable *table)
{
    fputc('{', out);
    emit_integer(out, table->start);
    fputs(", ", out);
    emit_integer(out, table->step);
    fprintf(out, ", %zu, at_items_%zu}", table->count, table->id);
}

void emit_tables(FILE *out, const Program *program)
{
    fputs("struct at_table { int64_t start, step; uint64_t count; const struct at_value *items; };\n"
          "static inline uint64_t at_slot(struct at_table t, int64_t k)\n"
          "{\n"
          "    if (!t.count || (t.step > 0 ? k < t.start : k > t.start)) return UINT64_MAX;\n"
          "    uint64_t d = t.step > 0 ? (uint64_t)k - (uint64_t)t.start : (uint64_t)t.start - (uint64_t)k;\n"
          "    uint64_t s = t.step > 0 ? (uint64_t)t.step : 0 - (uint64_t)t.step;\n"
          "    return d % s || d / s >= t.count ? UINT64_MAX : d / s;\n"
          "}\n"
          "static inline struct at_value at_lookup(struct at_table t, int64_t k, const char *file, int line)\n"
          "{\n"
          "    uint64_t slot = at_slot(t, k);\n"
          "    if (slot == UINT64_MAX) {\n"
          "        fprintf(stderr, \"%s:%d: enum index out of bounds\\n\", file, line);\n"
          "        exit(EXIT_FAILURE);\n"
          "    }\n"
          "    return t.items[slot];\n"
          "}\n", out);
    for (const RangeTable *t = program->tables; t; t = t->next) {
        for (RangeEntry *e = t->entries; e; e = e->next) {
            if (e->value->type != &text_type) continue;
            fputs("static const uint8_t ", out);
            emit_member_text(out, e);
            fputs("[] = ", out);
            emit_text(out, e->value->text.spelling);
            fputs(";\n", out);
        }
        fprintf(out, "static const struct at_value at_items_%zu[] = {\n", t->id);
        for (RangeEntry *e = t->entries; e; e = e->next) {
            fprintf(out, "    {%u, {", value_tag(e->value->type));
            if (e->value->type == &text_type) {
                fputs(".text = ", out);
                emit_member_text(out, e);
            } else {
                fputs(e->value->type == &bool_type ? ".boolean = " : ".number = ", out);
                emit_integer(out, e->value->value);
            }
            fputs("}},\n", out);
        }
        fprintf(out, "};\nstatic const struct at_table at_table_%zu = ", t->id);
        emit_table_initializer(out, t);
        fputs(";\n", out);
    }
}
