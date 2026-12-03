# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""Write the native module's init from the firmware build's ROM tables.

A native .mpy can't hold MicroPython's constant tables, because its qstrs are
numbered when it loads. This reads the tables the firmware build uses, so
they stay the only list of names, and writes C that fills the same tables in
at load time.

Run it: python3 gen_init.py ../src OUT.c
"""

import re
import sys
from pathlib import Path

# Conditions inside a table that the native build settles. Anything else stops
# the run, so a new #if is decided here rather than guessed.
KNOWN_CONDITIONS = {"MICROPY_PY_ARRAY": True}

TABLE = re.compile(r"static const mp_rom_map_elem_t (\w+)\[\] = \{\n(.*?)\n\};", re.S)
ENTRY = re.compile(
    r"\{\s*MP_ROM_QSTR\(MP_QSTR_(\w+)\),\s*(MP_ROM_PTR\(&(\w+)\)|MP_ROM_INT\((\w+)\)|MP_ROM_QSTR\(MP_QSTR_(\w+)\))\s*\},?"
)
TYPE = re.compile(
    r"MP_DEFINE_CONST_OBJ_TYPE\(\s*(\w+),\s*MP_QSTR_(\w+),\s*(\w+),(.*?)\n\);", re.S
)
DICT = re.compile(r"MP_DEFINE_CONST_DICT\((\w+),\s*(\w+)\)")
STATICMETHOD = re.compile(
    r"MP_DEFINE_CONST_STATICMETHOD_OBJ\((\w+),\s*MP_ROM_PTR\(&(\w+)\)\)"
)


def entries(body: str) -> list[tuple[str, str, str]]:
    out = []
    keep = [True]
    for line in body.splitlines():
        line = line.strip()
        if not line or line.startswith("//"):
            continue
        if line.startswith("#if "):
            cond = line[4:].strip()
            if cond not in KNOWN_CONDITIONS:
                sys.exit(
                    f"gen_init: unknown condition {cond!r}; add it to KNOWN_CONDITIONS"
                )
            keep.append(KNOWN_CONDITIONS[cond])
            continue
        if line.startswith("#endif"):
            keep.pop()
            continue
        if not all(keep):
            continue
        if line.startswith("PYGRAPHICS_BUILD_GLOBALS"):
            out.append(("__version__", "str", "PYGRAPHICS_VERSION"))
            out.append(("__revision__", "str", "PYGRAPHICS_REVISION"))
            continue
        m = ENTRY.fullmatch(line)
        if not m:
            sys.exit(f"gen_init: can't read table line {line!r}")
        name, _, ptr, num, qstr = m.groups()
        if ptr:
            out.append((name, "ptr", ptr))
        elif num:
            out.append((name, "int", num))
        else:
            out.append((name, "qstr", qstr))
    return out


def value(kind: str, v: str) -> str:
    if kind == "ptr":
        return f"MP_OBJ_FROM_PTR(&{v})"
    if kind == "int":
        return f"MP_OBJ_NEW_SMALL_INT({v})"
    if kind == "qstr":
        return f"MP_OBJ_NEW_QSTR(MP_QSTR_{v})"
    return f"mp_obj_new_str({v}, sizeof({v}) - 1)"


def main(src_dir: str, out_path: str) -> None:
    text = "".join(Path(p).read_text() for p in sorted(Path(src_dir).glob("*_mp.c")))
    tables = {name: entries(body) for name, body in TABLE.findall(text)}
    dicts = dict(DICT.findall(text))  # dict name -> table name
    types = TYPE.findall(text)

    c = [
        "// Written by natmod/gen_init.py from the firmware build's tables. Don't edit.",
        "",
    ]
    for tname, _, _, _ in types:
        short = tname.removeprefix("mp_type_")
        c.append(f"mp_obj_full_type_t gfx_natmod_type_{short};")
    for dname, table in dicts.items():
        if table == "graphics_module_globals_table":
            continue
        c.append(f"mp_map_elem_t {table}[{len(tables[table])}];")
        c.append(f"static MP_DEFINE_CONST_DICT({dname}, {table});")
    for obj, _ in STATICMETHOD.findall(text):
        c.append(f"mp_rom_obj_static_class_method_t {obj};")
    c += [
        "",
        "mp_obj_t mpy_init(mp_obj_fun_bc_t *self, size_t n_args, size_t n_kw, mp_obj_t *args) {",
        "    MP_DYNRUNTIME_INIT_ENTRY",
        "",
    ]
    for obj, fun in STATICMETHOD.findall(text):
        c.append(f"    {obj}.base.type = &mp_type_staticmethod;")
        c.append(f"    {obj}.fun = MP_OBJ_FROM_PTR(&{fun});")
    c.append("")
    for tname, qname, flags, slots in types:
        short = tname.removeprefix("mp_type_")
        var = f"gfx_natmod_type_{short}"
        c.append(f"    {var}.base.type = (void *)&mp_type_type;")
        c.append(f"    {var}.flags = {flags};")
        c.append(f"    {var}.name = MP_QSTR_{qname};")
        parts = [p.strip() for p in slots.split(",") if p.strip()]
        for i in range(0, len(parts), 2):
            slot, val = parts[i], parts[i + 1]
            if slot == "locals_dict":
                table = dicts[val.lstrip("&")]
                for n, (name, kind, v) in enumerate(tables[table]):
                    c.append(
                        f"    {table}[{n}] = (mp_map_elem_t) {{ MP_OBJ_NEW_QSTR(MP_QSTR_{name}), {value(kind, v)} }};"
                    )
                val = f"(void *){val}"
            c.append(f"    MP_OBJ_TYPE_SET_SLOT(&{var}, {slot}, {val}, {i // 2});")
        c.append("")
    for name, kind, v in tables["graphics_module_globals_table"]:
        if name == "__name__":
            continue
        c.append(f"    mp_store_global(MP_QSTR_{name}, {value(kind, v)});")
    c += ["", "    MP_DYNRUNTIME_INIT_EXIT", "}", ""]
    Path(out_path).write_text("\n".join(c))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
