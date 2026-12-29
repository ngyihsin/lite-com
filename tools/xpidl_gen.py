#!/usr/bin/env python3
"""Lightweight zero-dependency XPIDL -> modern C++ header generator.

Translates clean .xpidl interface specifications into ABI-stable C++17 headers
using XPCOM_DECLARE_INTERFACE and XPCOM_METHOD.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from pathlib import Path
import re
import sys
from typing import List, Optional, Tuple


UUID_RE = re.compile(
    r"^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
)

BUILTIN_TYPES = {
    "void": "void",
    "bool": "bool",
    "int8": "int8_t",
    "uint8": "uint8_t",
    "int16": "int16_t",
    "uint16": "uint16_t",
    "int32": "int32_t",
    "uint32": "uint32_t",
    "int64": "int64_t",
    "uint64": "uint64_t",
    "float": "float",
    "double": "double",
    "size": "size_t",
    "Result": "::xpcom::Result",
    "Uuid": "::xpcom::Uuid",
    "IID": "::xpcom::IID",
    "CID": "::xpcom::CID",
    "StringView": "::xpcom::StringView",
    "ByteSlice": "::xpcom::ByteSlice",
    "MutableByteSlice": "::xpcom::MutableByteSlice",
    "ISupports": "::xpcom::ISupports",
    "IBuffer": "::xpcom::IBuffer",
    "IRunnable": "::xpcom::IRunnable",
    "IEventTarget": "::xpcom::IEventTarget",
    "IThread": "::xpcom::IThread",
    "IEventLoop": "::xpcom::IEventLoop",
    "IFactory": "::xpcom::IFactory",
    "IComponentManager": "::xpcom::IComponentManager",
    "IComponentRegistrar": "::xpcom::IComponentRegistrar",
    "IWeakReference": "::xpcom::IWeakReference",
    "ISupportsWeakReference": "::xpcom::ISupportsWeakReference",
}

# Headers declaring xpcom types that the always-included headers do not provide.
TYPE_HEADERS = {
    "IRunnable": "xpcom/thread.hpp",
    "IEventTarget": "xpcom/thread.hpp",
    "IThread": "xpcom/thread.hpp",
    "IEventLoop": "xpcom/thread.hpp",
    "IFactory": "xpcom/factory.hpp",
    "IComponentManager": "xpcom/factory.hpp",
    "IComponentRegistrar": "xpcom/factory.hpp",
    "IWeakReference": "xpcom/weak_ref.hpp",
    "ISupportsWeakReference": "xpcom/weak_ref.hpp",
}

PASS_BY_CONST_REF = {"Uuid", "IID", "CID"}


@dataclass
class Token:
    kind: str
    value: str
    line: int


@dataclass
class Param:
    direction: str  # "in", "out", "inout"
    type_name: str
    pointer_depth: int
    name: str


@dataclass
class Method:
    return_type: str
    return_ptr_depth: int
    name: str
    params: List[Param]
    is_const: bool = False
    docs: List[str] = field(default_factory=list)


@dataclass
class ConstDecl:
    type_name: str
    name: str
    value: str
    docs: List[str] = field(default_factory=list)


@dataclass
class AttributeDecl:
    readonly: bool
    type_name: str
    pointer_depth: int
    name: str
    docs: List[str] = field(default_factory=list)


@dataclass
class InterfaceDecl:
    name: str
    base_name: str
    uuid: str
    consts: List[ConstDecl] = field(default_factory=list)
    attributes: List[AttributeDecl] = field(default_factory=list)
    methods: List[Method] = field(default_factory=list)
    docs: List[str] = field(default_factory=list)


@dataclass
class IdlFile:
    module_name: Optional[str] = None
    imports: List[str] = field(default_factory=list)
    forward_decls: List[str] = field(default_factory=list)
    interfaces: List[InterfaceDecl] = field(default_factory=list)


class ParseError(Exception):
    def __init__(self, line: int, message: str):
        super().__init__(f"line {line}: {message}")
        self.line = line
        self.message = message


TOKEN_SPEC = [
    ("DOC", r"///[^\n]*"),
    ("LINE_COMMENT", r"//[^\n]*"),
    ("BLOCK_COMMENT", r"/\*[\s\S]*?\*/"),
    ("STRING", r'"(?:\\.|[^"\\])*"'),
    ("HEX", r"0[xX][0-9a-fA-F]+"),
    ("NUMBER", r"-?[0-9]+(?:\.[0-9]+)?"),
    ("SCOPE", r"::"),
    ("IDENT", r"[A-Za-z_][A-Za-z0-9_]*"),
    ("PUNCT", r"[\[\](){}:;,=*]"),
    ("NEWLINE", r"\n"),
    ("SKIP", r"[ \t\r]+"),
    ("MISMATCH", r"."),
]
TOKEN_RE = re.compile("|".join(f"(?P<{name}>{pat})" for name, pat in TOKEN_SPEC))


def tokenize(source: str) -> List[Token]:
    tokens: List[Token] = []
    line = 1
    for m in TOKEN_RE.finditer(source):
        kind = m.lastgroup
        value = m.group()
        if kind == "NEWLINE":
            line += 1
            continue
        if kind in ("SKIP", "LINE_COMMENT"):
            continue
        if kind == "BLOCK_COMMENT":
            line += value.count("\n")
            continue
        if kind == "MISMATCH":
            raise ParseError(line, f"unexpected character {value!r}")
        tokens.append(Token(kind, value, line))
    tokens.append(Token("EOF", "", line))
    return tokens


class Parser:
    def __init__(self, tokens: List[Token]):
        self.tokens = tokens
        self.pos = 0
        self.pending_docs: List[str] = []

    def _consume_docs(self) -> None:
        while self.pos < len(self.tokens) and self.tokens[self.pos].kind == "DOC":
            text = self.tokens[self.pos].value[3:].strip()
            self.pending_docs.append(text)
            self.pos += 1

    def take_docs(self) -> List[str]:
        self._consume_docs()
        docs = self.pending_docs
        self.pending_docs = []
        return docs

    def peek(self) -> Token:
        self._consume_docs()
        return self.tokens[self.pos]

    def advance(self) -> Token:
        self._consume_docs()
        tok = self.tokens[self.pos]
        self.pos += 1
        return tok

    def expect(self, kind: str, value: Optional[str] = None) -> Token:
        tok = self.advance()
        if tok.kind != kind or (value is not None and tok.value != value):
            expected = f"{kind}({value})" if value else kind
            raise ParseError(tok.line, f"expected {expected}, got {tok.kind}({tok.value!r})")
        return tok

    def parse_qualified_name(self) -> str:
        parts = [self.expect("IDENT").value]
        while self.peek().kind == "SCOPE":
            self.advance()
            parts.append(self.expect("IDENT").value)
        return "::".join(parts)

    def parse_type(self) -> Tuple[str, int]:
        name = self.parse_qualified_name()
        ptr_depth = 0
        while self.peek().kind == "PUNCT" and self.peek().value == "*":
            self.advance()
            ptr_depth += 1
        return name, ptr_depth

    def parse_file(self) -> IdlFile:
        idl = IdlFile()
        while self.peek().kind != "EOF":
            docs = self.take_docs()
            tok = self.peek()
            if tok.kind == "EOF":
                break
            if tok.kind == "IDENT" and tok.value == "module":
                self.advance()
                idl.module_name = self.parse_qualified_name()
                self.expect("PUNCT", ";")
            elif tok.kind == "IDENT" and tok.value == "import":
                self.advance()
                path_tok = self.expect("STRING")
                idl.imports.append(path_tok.value[1:-1])
                self.expect("PUNCT", ";")
            elif tok.kind == "PUNCT" and tok.value == "[":
                attrs = self.parse_attribute_list()
                iface = self.parse_interface(attrs, docs)
                idl.interfaces.append(iface)
            elif tok.kind == "IDENT" and tok.value == "interface":
                self.advance()
                name = self.expect("IDENT").value
                self.expect("PUNCT", ";")
                idl.forward_decls.append(name)
            else:
                raise ParseError(tok.line, f"unexpected top-level token {tok.value!r}")
        return idl

    def parse_attribute_list(self) -> dict[str, str]:
        self.expect("PUNCT", "[")
        attrs: dict[str, str] = {}
        while not (self.peek().kind == "PUNCT" and self.peek().value == "]"):
            key_tok = self.expect("IDENT")
            val = ""
            if self.peek().kind == "PUNCT" and self.peek().value == "(":
                self.advance()
                vtok = self.advance()
                if vtok.kind == "STRING":
                    val = vtok.value[1:-1]
                else:
                    val = vtok.value
                self.expect("PUNCT", ")")
            attrs[key_tok.value] = val
            if self.peek().kind == "PUNCT" and self.peek().value == ",":
                self.advance()
        self.expect("PUNCT", "]")
        return attrs

    def parse_interface(self, attrs: dict[str, str], docs: List[str]) -> InterfaceDecl:
        kw = self.expect("IDENT", "interface")
        name = self.expect("IDENT").value
        base_name = "ISupports"
        if self.peek().kind == "PUNCT" and self.peek().value == ":":
            self.advance()
            base_name = self.parse_qualified_name()

        uuid = attrs.get("uuid", "")
        if not UUID_RE.match(uuid):
            raise ParseError(
                kw.line,
                f"interface {name} requires a valid [uuid(\"xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx\")] attribute",
            )

        self.expect("PUNCT", "{")
        iface = InterfaceDecl(name=name, base_name=base_name, uuid=uuid.lower(), docs=docs)

        while not (self.peek().kind == "PUNCT" and self.peek().value == "}"):
            member_docs = self.take_docs()
            if self.peek().kind == "PUNCT" and self.peek().value == "}":
                break
            tok = self.peek()
            if tok.kind == "IDENT" and tok.value == "const":
                iface.consts.append(self.parse_const(member_docs))
            elif tok.kind == "IDENT" and tok.value in ("readonly", "attribute"):
                iface.attributes.append(self.parse_interface_attribute(member_docs))
            else:
                iface.methods.append(self.parse_method(member_docs))

        self.expect("PUNCT", "}")
        self.expect("PUNCT", ";")
        return iface

    def parse_const(self, docs: List[str]) -> ConstDecl:
        self.expect("IDENT", "const")
        type_name, ptr_depth = self.parse_type()
        if ptr_depth != 0:
            raise ParseError(self.peek().line, "const declarations cannot have pointer types")
        name = self.expect("IDENT").value
        self.expect("PUNCT", "=")
        val_tok = self.advance()
        if val_tok.kind not in ("NUMBER", "HEX", "STRING", "IDENT"):
            raise ParseError(val_tok.line, f"invalid const value {val_tok.value!r}")
        self.expect("PUNCT", ";")
        return ConstDecl(type_name=type_name, name=name, value=val_tok.value, docs=docs)

    def parse_interface_attribute(self, docs: List[str]) -> AttributeDecl:
        readonly = False
        if self.peek().value == "readonly":
            readonly = True
            self.advance()
        self.expect("IDENT", "attribute")
        type_name, ptr_depth = self.parse_type()
        name = self.expect("IDENT").value
        self.expect("PUNCT", ";")
        return AttributeDecl(
            readonly=readonly,
            type_name=type_name,
            pointer_depth=ptr_depth,
            name=name,
            docs=docs,
        )

    def parse_method(self, docs: List[str]) -> Method:
        ret_type, ret_ptr = self.parse_type()
        name = self.expect("IDENT").value
        self.expect("PUNCT", "(")
        params: List[Param] = []
        while not (self.peek().kind == "PUNCT" and self.peek().value == ")"):
            dir_tok = self.expect("IDENT")
            if dir_tok.value not in ("in", "out", "inout"):
                raise ParseError(
                    dir_tok.line,
                    f"parameter must start with 'in', 'out', or 'inout', got {dir_tok.value!r}",
                )
            p_type, p_ptr = self.parse_type()
            p_name = self.expect("IDENT").value
            params.append(Param(dir_tok.value, p_type, p_ptr, p_name))
            if self.peek().kind == "PUNCT" and self.peek().value == ",":
                self.advance()
        self.expect("PUNCT", ")")
        is_const = False
        if self.peek().kind == "IDENT" and self.peek().value == "const":
            is_const = True
            self.advance()
        self.expect("PUNCT", ";")
        return Method(
            return_type=ret_type,
            return_ptr_depth=ret_ptr,
            name=name,
            params=params,
            is_const=is_const,
            docs=docs,
        )


def map_cpp_type(type_name: str, ptr_depth: int = 0) -> str:
    base = BUILTIN_TYPES.get(type_name, type_name)
    return base + ("*" * ptr_depth)


def import_to_include(path: str) -> str:
    """Maps an imported .xpidl to its generated header; other imports are included as is.

    xpcom_generate_idl() writes every header directly into one include directory, named after
    the IDL file up to its first dot, so the directory part of the import is dropped.
    """
    if not path.endswith(".xpidl"):
        return path
    return re.split(r"[/\\]", path)[-1].split(".")[0] + ".hpp"


def required_type_headers(idl: IdlFile) -> List[str]:
    """Returns the extra xpcom headers needed by the types that `idl` refers to."""
    names = set()
    for iface in idl.interfaces:
        names.add(iface.base_name)
        names.update(c.type_name for c in iface.consts)
        names.update(a.type_name for a in iface.attributes)
        for m in iface.methods:
            names.add(m.return_type)
            names.update(p.type_name for p in m.params)

    headers = set()
    for name in names:
        if name in BUILTIN_TYPES:
            headers.add(TYPE_HEADERS.get(name))
        elif name.startswith("xpcom::"):
            headers.add(TYPE_HEADERS.get(name[len("xpcom::"):]))
    return sorted(h for h in headers if h is not None)


def format_param(p: Param) -> str:
    cpp_t = map_cpp_type(p.type_name, p.pointer_depth)
    if p.direction == "in":
        if p.pointer_depth == 0 and p.type_name in PASS_BY_CONST_REF:
            return f"const {cpp_t}& {p.name}"
        return f"{cpp_t} {p.name}"
    # out and inout pass by pointer
    return f"{cpp_t}* {p.name}"


def expand_interface_methods(iface: InterfaceDecl) -> List[Tuple[str, str, List[str], bool, List[str]]]:
    """Returns list of (ret_cpp, method_name, param_strs, is_const, docs)."""
    expanded: List[Tuple[str, str, List[str], bool, List[str]]] = []

    for attr in iface.attributes:
        cpp_t = map_cpp_type(attr.type_name, attr.pointer_depth)
        expanded.append(("::xpcom::Result", f"Get{attr.name}", [f"{cpp_t}* out_value"], True, attr.docs))
        if not attr.readonly:
            if attr.pointer_depth == 0 and attr.type_name in PASS_BY_CONST_REF:
                in_param = f"const {cpp_t}& value"
            else:
                in_param = f"{cpp_t} value"
            expanded.append(("::xpcom::Result", f"Set{attr.name}", [in_param], False, []))

    for m in iface.methods:
        ret_cpp = map_cpp_type(m.return_type, m.return_ptr_depth)
        param_strs = [format_param(p) for p in m.params]
        expanded.append((ret_cpp, m.name, param_strs, m.is_const, m.docs))

    return expanded


def generate_header(idl: IdlFile, source_name: str) -> str:
    lines: List[str] = []
    lines.append("// AUTO-GENERATED FILE - DO NOT EDIT DIRECTLY.")
    lines.append(f"// Generated from: {source_name} by xpidl_gen.py")
    lines.append("#pragma once")
    lines.append("")
    lines.append("#include <cstddef>")
    lines.append("#include <cstdint>")
    lines.append("")
    lines.append('#include "xpcom/abi.hpp"')
    lines.append('#include "xpcom/result.hpp"')
    lines.append('#include "xpcom/slice.hpp"')
    lines.append('#include "xpcom/supports.hpp"')
    lines.append('#include "xpcom/uuid.hpp"')

    for header in required_type_headers(idl):
        lines.append(f'#include "{header}"')

    for imp in idl.imports:
        lines.append(f'#include "{import_to_include(imp)}"')

    lines.append("")
    if idl.module_name:
        lines.append(f"namespace {idl.module_name} {{")
        lines.append("")

    for fwd in idl.forward_decls:
        lines.append(f"struct {fwd};")
    if idl.forward_decls:
        lines.append("")

    macro_blocks: List[str] = []

    for iface in idl.interfaces:
        base_cpp = map_cpp_type(iface.base_name)
        for doc in iface.docs:
            lines.append(f"// {doc}")
        lines.append(f"struct {iface.name} : public {base_cpp} {{")
        lines.append(f'  XPCOM_DECLARE_INTERFACE({iface.name}, {base_cpp}, "{iface.uuid}")')

        if iface.consts:
            lines.append("")
            for c in iface.consts:
                for doc in c.docs:
                    lines.append(f"  // {doc}")
                c_type = map_cpp_type(c.type_name)
                lines.append(f"  static constexpr {c_type} {c.name} = {c.value};")

        expanded = expand_interface_methods(iface)
        if expanded:
            lines.append("")
        macro_lines = [f"#define XPCOM_DECL_{iface.name.upper()} \\"]
        for ret_cpp, m_name, param_strs, is_const, m_docs in expanded:
            for doc in m_docs:
                lines.append(f"  // {doc}")
            params_joined = ", ".join(param_strs)
            const_suffix = " const" if is_const else ""
            lines.append(f"  XPCOM_METHOD({ret_cpp}) {m_name}({params_joined}){const_suffix} = 0;")
            macro_lines.append(
                f"  XPCOM_METHOD_IMPL({ret_cpp}) {m_name}({params_joined}){const_suffix} override; \\"
            )

        lines.append("};")
        lines.append("")

        if len(macro_lines) > 1:
            macro_lines[-1] = macro_lines[-1][:-2]  # strip trailing " \"
            macro_blocks.append("\n".join(macro_lines))

    if idl.module_name:
        lines.append(f"}}  // namespace {idl.module_name}")
        lines.append("")

    if macro_blocks:
        lines.append("// Convenience implementation declaration macros (optional).")
        for block in macro_blocks:
            lines.append(block)
            lines.append("")

    return "\n".join(lines)


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Compile .xpidl into an ABI-safe C++ header.")
    ap.add_argument("input", type=Path, help="Input .xpidl file")
    ap.add_argument("-o", "--output", type=Path, required=True, help="Output .hpp file")
    args = ap.parse_args(argv)

    try:
        source = args.input.read_text(encoding="utf-8")
        tokens = tokenize(source)
        idl = Parser(tokens).parse_file()
        header = generate_header(idl, args.input.name)
    except ParseError as exc:
        print(f"{args.input}:{exc.line}: error: {exc.message}", file=sys.stderr)
        return 1

    args.output.parent.mkdir(parents=True, exist_ok=True)
    # Only rewrite if content changed to preserve CMake incremental build timestamps.
    if args.output.exists() and args.output.read_text(encoding="utf-8") == header:
        return 0
    args.output.write_text(header, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
