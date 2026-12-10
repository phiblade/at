"""Generate the direct At API from a Flecs source checkout using libclang."""
import argparse
import os
from pathlib import Path
import sys

from clang import cindex as c


# These native records expose the fields used to describe a system and iterate
# dense component batches. C owns every byte of their layout, including fields
# omitted here. Other records are opaque when they occur behind pointers.
FIELDS = {
    'ecs_entities_t': 'ids count alive_count',
    'ecs_query_count_t': 'results entities tables',
    'ecs_table_range_t': 'table offset count',
    'ecs_ref_t': 'entity',
    'ecs_entity_desc_t': 'id name symbol use_low_id',
    'ecs_type_info_t': 'size alignment',
    'ecs_component_desc_t': 'entity type',
    'ecs_query_desc_t': 'expr flags',
    'ecs_system_desc_t': 'entity query phase callback ctx',
    'ecs_iter_t': 'world count entities delta_time ctx',
}
SCALARS = {
    'void': 'Void', '_Bool': 'CBool', 'char': 'CChar',
    'signed char': 'CSChar', 'unsigned char': 'CUChar',
    'short': 'CShort', 'unsigned short': 'CUShort',
    'int': 'CInt', 'unsigned int': 'CUInt',
    'long': 'CLong', 'unsigned long': 'CULong',
    'long long': 'CLongLong', 'unsigned long long': 'CULongLong',
    'float': 'CFloat', 'double': 'CDouble', 'size_t': 'CSize',
    'ptrdiff_t': 'CPtrDiff',
    **{f'{sign}int{bits}_t': ('U' if sign else 'I') + str(bits)
       for sign in ('', 'u') for bits in (8, 16, 32, 64)},
}
KEYWORDS = set('return throw throws panic struct import if unless is match else while do for true false and or not as'.split())


class Unsupported(Exception):
    """A C type cannot be represented faithfully in this binding."""


def writable(spelling):
    if spelling.endswith('@'):
        return spelling[:-1] + '~@'
    return '~' + spelling


def generate(header, clang_args):
    unit = c.Index.create().parse(str(header), args=['-x', 'c', '-std=c11', '-I' + str(header.parent), *clang_args])
    errors = [str(d) for d in unit.diagnostics if d.severity >= c.Diagnostic.Error]
    if errors:
        raise SystemExit('\n'.join(errors))

    nodes = list(unit.cursor.get_children())
    typedefs = {n.spelling: n for n in nodes if n.kind == c.CursorKind.TYPEDEF_DECL}
    headers = {header, *(header.parent / 'flecs/addons' / f'{n}.h'
                         for n in ('system', 'pipeline', 'frame'))}
    declarations = {}

    def translate(t, needed, through_pointer=False):
        if t.is_volatile_qualified():
            raise Unsupported(t.spelling)
        if t.kind in (c.TypeKind.POINTER, c.TypeKind.INCOMPLETEARRAY):
            # In a C parameter list an unsized array is adjusted to a pointer.
            target = t.get_pointee() if t.kind == c.TypeKind.POINTER else t.element_type
            result = translate(target, needed, through_pointer=True)
            if not target.is_const_qualified():
                # Qualify the immediately preceding pointer, or the base type.
                result = writable(result)
            return result + '@'
        spelling = t.spelling.removeprefix('const ')
        if spelling in SCALARS:
            return SCALARS[spelling]
        if spelling.startswith('struct '):
            spelling = spelling.removeprefix('struct ')
        if spelling not in typedefs or not spelling.startswith('ecs_'):
            raise Unsupported(t.spelling)
        needed.add(spelling)
        decl = typedefs[spelling].underlying_typedef_type
        canonical = decl.get_canonical()
        if canonical.kind == c.TypeKind.RECORD:
            if spelling not in FIELDS and not through_pointer:
                raise Unsupported(spelling + ' by value')
            declarations.setdefault(spelling, 'type ' + spelling)
        elif canonical.kind == c.TypeKind.POINTER and canonical.get_pointee().kind == c.TypeKind.FUNCTIONPROTO:
            # Keep typedefs like size_t and uint64_t in the source signature.
            proto = decl.get_pointee()
            if proto.kind != c.TypeKind.FUNCTIONPROTO or proto.is_function_variadic():
                raise Unsupported(spelling)
            params = [translate(arg, needed) for arg in proto.argument_types()]
            result = translate(proto.get_result(), needed)
            declarations[spelling] = f'type {spelling} = ({", ".join(params)}): {result}'
        else:
            if canonical.kind == c.TypeKind.ENUM:
                raise Unsupported(spelling)
            result = translate(decl, needed)
            declarations[spelling] = f'type {spelling} = {result}'
        return spelling

    used = set()
    for record, names in FIELDS.items():
        decl = typedefs[record].underlying_typedef_type.get_declaration().get_definition()
        fields = {f.spelling: f.type for f in decl.get_children() if f.kind == c.CursorKind.FIELD_DECL}
        lines = [f'type {record}:']
        for name in names.split():
            typ = fields[name]
            value = translate(typ, used)
            descriptor = record.endswith('_desc_t') or record == 'ecs_type_info_t'
            if descriptor and not typ.is_const_qualified():
                value = writable(value)
            lines.append(f'    {name}: {value}')
        declarations[record] = '\n'.join(lines)
        used.add(record)

    functions, values, skipped = {}, {}, {}
    for node in nodes:
        name = node.spelling
        if not node.location.file or Path(node.location.file.name).resolve() not in headers:
            continue
        needed = set()
        if node.kind == c.CursorKind.VAR_DECL and name.startswith('Ecs') and node.type.is_const_qualified():
            try:
                values[name] = f'{name}: {translate(node.type, needed)}'
            except Unsupported:
                continue
        elif node.kind == c.CursorKind.FUNCTION_DECL and name.startswith('ecs_'):
            try:
                if node.type.is_function_variadic():
                    raise Unsupported('variadic')
                params = []
                for index, arg in enumerate(node.get_arguments()):
                    label = arg.spelling or f'arg{index}'
                    if label in KEYWORDS:
                        label += '_'
                    params.append(f'{label}: {translate(arg.type, needed)}')
                result = translate(node.result_type, needed)
                functions[name] = f'{name} := ({", ".join(params)}): {result}'
            except Unsupported as reason:
                skipped[name] = str(reason)
                continue
        else:
            continue
        used.update(needed)
    sections = ['# Generated by bindings/flecs/generate.py from the Flecs C headers.',
                'header "flecs.h"', '\n'.join('export ' + declarations[k] for k in sorted(used)),
                '\n'.join('export ' + values[k] for k in sorted(values)),
                '\n'.join('export ' + functions[k] for k in sorted(functions))]
    if skipped:
        details = '\n'.join(f'{name}: {reason}' for name, reason in sorted(skipped.items()))
        raise SystemExit('Unmapped Flecs functions:\n' + details)
    return '\n\n'.join(sections) + '\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checkout', type=Path)
    parser.add_argument('--clang-arg', action='append', default=[])
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if os.getenv('LIBCLANG_FILE'):
        c.Config.set_library_file(os.environ['LIBCLANG_FILE'])
    content = generate(args.checkout.resolve() / 'include/flecs.h', args.clang_arg)
    output = Path(__file__).parent / 'src/index.at'
    if args.check:
        if output.read_text() != content:
            sys.exit('generated Flecs declarations have changed')
    else:
        output.write_text(content)
