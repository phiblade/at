#define _XOPEN_SOURCE 700
#include "program.h"
#include "compile.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* File numbers in a unity build are discovery ordinals. Separate objects
   need the same C identifiers even when compiled from different entry points. */
static uint64_t hash_bytes(uint64_t h, const char *s, size_t n)
{
    for (size_t i = 0; i < n; ++i)
        h = (h ^ (unsigned char)s[i]) * UINT64_C(1099511628211);
    return h;
}

#define SEED UINT64_C(14695981039346656037)
#define MAGIC "# atc-interface 1 "

bool set_unit_identity(SourceFile *file)
{
    size_t len = strlen(file->path);
    if (len > 4 && !strcmp(file->path + len - 4, ".ati")) {
        file->interface_file = true;
        const char *s = file->text ? file->text : "";
        char *end;
        if (!strncmp(s, MAGIC, sizeof MAGIC - 1)) {
            s += sizeof MAGIC - 1;
            errno = 0;
            uint64_t id = strtoull(s, &end, 16);
            if (!errno && id && id <= SIZE_MAX && strspn(s, "0123456789abcdef") == (size_t)(end - s)) {
                file->id = (size_t)id;
                file->raises = !strncmp(end, " raises", 7);
                if (file->raises) end += 7;
                if (*end == '\n' || *end == '\r') return true;
            }
        }
        fprintf(stderr, "at: invalid or incompatible interface: %s\n", file->path);
        return false;
    }
    char *canonical = realpath(file->path, NULL);
    if (!canonical) { perror(file->path); return false; }
    const char *path = canonical;
    uint64_t hash = SEED;
    if (file->package && file->package->id) {
        char *root = realpath(file->package->source_dir, NULL);
        size_t n = root ? strlen(root) : 0;
        if (root && !strncmp(canonical, root, n) && (n == 1 || canonical[n] == '/')) {
            const char *id = file->package->id;
            hash = hash_bytes(hash, id, strlen(id) + 1);
            path += n == 1 ? 1 : n + 1;
        }
        free(root);
    }
    file->id = hash_bytes(hash, path, strlen(path));
    free(canonical);
    return true;
}

static uint64_t named_id(size_t module, Token name)
{
    return hash_bytes(SEED ^ module, name.text, name.length);
}

/* Hash each dimension separately. A weighted sum would conflate common
   nested array sizes such as [38][1] and [1][2]. */
static uint64_t combine(uint64_t id, uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i) {
        id = (id ^ (value & 255)) * UINT64_C(1099511628211);
        value >>= 8;
    }
    return id;
}

static uint64_t type_id(Type *type);

/* Stop at a named record. That also breaks cycles through pointers. */
static uint64_t layout_id(const Type *type)
{
    if (type->slice) return combine(type_id(type->slice) ^ '[', '@');
    if (type->record && type->record->shape_id) {
        uint64_t id = SEED;
        for (Member *m = type->record->fields; m; m = m->next)
            id = combine(named_id(id, m->name), type_id(m->type.resolved));
        return id;
    }
    if (type->record) return named_id(type->record->file->id, type->name);
    if (type->native_decl) return named_id(type->native_decl->file->id, type->name);
    if (type->keys) return named_id(type->keys->file->id, type->keys->key_type.name);
    if (type->pointee) return combine(type_id(type->pointee) ^ '@', type->pointer_access);
    if (type->element) return combine(type_id(type->element) ^ '[', type->length);
    if (type->call_result) {
        uint64_t id = SEED ^ type_id(type->call_result);
        for (FailureSpec *e = type->errors; e; e = e->next)
            id ^= combine(type_id(e->type.resolved), e->panic);
        for (Member *m = type->parameters; m; m = m->next)
            id = combine(id, type_id(m->type.resolved));
        return id;
    }
    if (type->alternatives) {
        uint64_t id = 0;
        for (Alternative *a = type->alternatives; a; a = a->next)
            id ^= combine(SEED, type_id(a->type));
        return id;
    }
    return named_id(0, type->name);
}

static uint64_t type_id(Type *type)
{
    if (!type->link_id) type->link_id = layout_id(type);
    return type->link_id;
}

static void stable_tags(Alternative *items)
{
    for (Alternative *a = items; a; a = a->next) {
        Type *type = a->type;
        if (type->tag >= TAG_FIRST_USER)
            type->tag = (unsigned)type_id(type) | 0x80000000u;
    }
}

void stabilize_layouts(Program *program)
{
    for (SourceFile *file = program->initializers; file; file = file->next_init)
        if (file->separate)
            for (Statement *s = file->bindings.first; s; s = s->next)
                s->module = file;
    for (Type *array = program->arrays; array; array = array->next)
        array->array_id = type_id(array);
    for (Type *v = program->variants; v; v = v->next) {
        v->variant_id = type_id(v);
        stable_tags(v->alternatives);
    }
    stable_tags(program->exception_types);
}

/* Keep the original declaration when the compiler will need its body,
   including specializations and computations used in static initializers. */
static bool needs_body(const Function *f)
{
    if (f->generic || f->registers_callback || f->used_in_initializer || f->result.resolved->closure)
        return true;
    for (Member *m = f->parameters; m; m = m->next)
        if (m->type.resolved->call_result) return true;
    if (f->result.name.text) return false;
    const Type *t = f->result.resolved;
    if (t->record) return t->record->file != f->file || t->record->shape_id;
    return t->alternatives || t->call_result || t->native_decl || t->keys || t->table ||
           t->element || (!t->name.text && t != &text_type) || (t->pointee && t != &text_type);
}

/* A versioned, parseable At interface. Source slices preserve imports,
   native declarations, defaults, aliases and the original throws clauses.
   Only a generated interface may use the body marker. */
bool write_interface(FILE *out, const SourceFile *file)
{
    fprintf(out, MAGIC "%zx%s\n", file->id, file->raises ? " raises" : "");
    const char *cursor = file->text ? file->text : "";
    for (Function *f = file->functions; f; f = f->next) {
        if (!f->arrow || f->instance_id || f->name.kind != TOK_NAME || needs_body(f)) continue;
        if (!f->result.name.text) {
            const char *end = f->result_site;
            while (end > cursor && (end[-1] == ' ' || end[-1] == '\t')) --end;
            fwrite(cursor, 1, end - cursor, out);
            const Type *type = f->result.resolved;
            if (type == &text_type) fputs(": U8@ ", out);
            else fprintf(out, ": %.*s ", (int)type->name.length, type->name.text);
            cursor = f->result_site;
        }
        fwrite(cursor, 1, f->arrow - cursor, out);
        fputs("=> ...", out);
        cursor = f->body_end;
    }
    fputs(cursor, out);
    return !ferror(out);
}
