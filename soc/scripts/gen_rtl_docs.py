#!/usr/bin/env python3
"""Generate a Markdown reference for the roco SystemVerilog sources.

The RTL uses Doxygen-style doc comments.  Doxygen itself cannot parse
SystemVerilog, so this script extracts the module headers, parameters and
ports and writes one Markdown page per module plus an index.  The generated
pages are consumed by Doxygen via the normal Markdown input path.

Conventions (see docs/rtl_style.md):

* Every source file starts with a ``/// @file`` block.
* Every module has a ``/// @brief`` and ``/// @details`` block.
* Parameters and ports are documented inline with ``///<`` or with a
  preceding ``///`` comment.  Related ports may share a ``/// @name`` /
  ``/// @{`` ... ``/// @}`` group.

Usage:
    python3 scripts/gen_rtl_docs.py            # write build/docs/rtl
    python3 scripts/gen_rtl_docs.py --check    # verify doc coverage
    python3 scripts/gen_rtl_docs.py --out DIR  # choose output directory
"""

from __future__ import annotations

import argparse
import dataclasses
import re
import sys
from pathlib import Path
from typing import Iterable

RTL_DIR = Path("rtl")
DEFAULT_OUT = Path("build/docs/rtl")

DIRECTIONS = {"input", "output", "inout", "ref"}
IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_$]*")


@dataclasses.dataclass
class Doc:
    """A parsed doc-comment block."""

    brief: str = ""
    details: list[str] = dataclasses.field(default_factory=list)
    notes: list[str] = dataclasses.field(default_factory=list)
    see: list[str] = dataclasses.field(default_factory=list)
    group: str | None = None
    group_open: bool = False
    group_close: bool = False
    file: str | None = None
    raw: list[str] = dataclasses.field(default_factory=list)

    @property
    def description(self) -> str:
        parts = []
        if self.brief:
            parts.append(self.brief)
        parts.extend(self.details)
        return "\n\n".join(parts).strip()


@dataclasses.dataclass
class Param:
    name: str
    type: str
    default: str
    doc: Doc
    conditional: str
    line: int

    @property
    def description(self) -> str:
        return self.doc.description


@dataclasses.dataclass
class Port:
    name: str
    direction: str
    type: str
    doc: Doc
    conditional: str
    line: int
    group: str | None = None

    @property
    def description(self) -> str:
        return self.doc.description


@dataclasses.dataclass
class Module:
    name: str
    path: Path
    doc: Doc
    params: list[Param]
    ports: list[Port]
    instantiates: list[str]
    line: int


@dataclasses.dataclass
class SourceFile:
    path: Path
    doc: Doc
    modules: list[Module]


class ParseError(Exception):
    pass


# ---------------------------------------------------------------------------
# Comment and token helpers


def _strip_comment_markers(text: str) -> str:
    text = text.strip()
    if text.startswith("///<"):
        text = text[4:]
    elif text.startswith("///"):
        text = text[3:]
    elif text.startswith("//!<"):
        text = text[4:]
    elif text.startswith("//!"):
        text = text[3:]
    elif text.startswith("//"):
        text = text[2:]
    elif text.startswith("/**"):
        text = text[3:]
        if text.endswith("*/"):
            text = text[:-2]
    elif text.startswith("/*"):
        text = text[2:]
        if text.endswith("*/"):
            text = text[:-2]
    text = text.strip()
    if text.startswith("*"):
        text = text[1:].strip()
    return text


def _is_comment_only(line: str) -> bool:
    stripped = line.strip()
    return stripped.startswith("//") or stripped.startswith("/*") or stripped.startswith("*")


def parse_doc(lines: Iterable[str]) -> Doc:
    """Parse Doxygen-style tags from comment lines (markers included)."""
    doc = Doc()
    in_details = False
    for raw in lines:
        text = _strip_comment_markers(raw)
        doc.raw.append(text)
        if not text:
            if in_details and doc.details and doc.details[-1] != "":
                doc.details.append("")
            continue
        match = re.match(r"@(\w+)\b\s*(.*)", text)
        if match:
            tag, value = match.group(1), match.group(2).strip()
            if tag == "brief":
                doc.brief = value
                in_details = False
            elif tag == "details":
                in_details = True
                if value:
                    doc.details.append(value)
            elif tag == "note":
                doc.notes.append(value)
                in_details = False
            elif tag == "see":
                doc.see.append(value)
                in_details = False
            elif tag == "file":
                doc.file = value
                in_details = False
            elif tag == "name":
                doc.group = value
                in_details = False
            elif tag == "param":
                # Parameter docs live on the parameter itself; keep the text
                # in details so free-form headers remain readable.
                if value:
                    doc.details.append(value)
                in_details = True
            elif tag in {"{", "}"}:
                if tag == "{":
                    doc.group_open = True
                else:
                    doc.group_close = True
                in_details = False
            else:
                # Unknown tags are preserved as prose rather than dropped.
                if value:
                    doc.details.append(f"@{tag} {value}")
                in_details = True
        elif text in {"@{", "@}"}:
            doc.group_open = text == "@{"
            doc.group_close = text == "@}"
            in_details = False
        else:
            if in_details:
                doc.details.append(text)
            elif not doc.brief:
                doc.brief = text
            else:
                doc.details.append(text)
    while doc.details and doc.details[-1] == "":
        doc.details.pop()
    return doc


def _blank_comments(code: str) -> tuple[str, dict[int, list[tuple[int, str]]]]:
    """Replace comments with spaces, preserving line/column positions.

    Returns the cleaned source and a map of 1-based line number to a list of
    ``(column, comment_text)`` tuples.  Block comments are attached to the
    line on which each comment line starts, which is what the leading and
    trailing doc lookups expect.
    """
    out: list[str] = []
    comments: dict[int, list[tuple[int, str]]] = {}
    i = 0
    line = 1
    col = 0
    while i < len(code):
        ch = code[i]
        nxt = code[i + 1] if i + 1 < len(code) else ""
        if ch == "/" and nxt == "/":
            j = code.find("\n", i)
            if j < 0:
                j = len(code)
            text = code[i:j]
            comments.setdefault(line, []).append((col, text))
            out.append(" " * (j - i))
            i = j
            continue
        if ch == "/" and nxt == "*":
            j = code.find("*/", i + 2)
            j = len(code) - 2 if j < 0 else j
            text = code[i : j + 2]
            comments.setdefault(line, []).append((col, text))
            # Preserve newlines so line numbers and offsets stay aligned.
            for part in text:
                if part == "\n":
                    out.append("\n")
                    line += 1
                    col = 0
                else:
                    out.append(" ")
                    col += 1
            i = j + 2
            continue
        out.append(ch)
        if ch == "\n":
            line += 1
            col = 0
        else:
            col += 1
        i += 1
    return "".join(out), comments


def _line_starts(text: str) -> list[int]:
    starts = [0]
    for pos, ch in enumerate(text):
        if ch == "\n":
            starts.append(pos + 1)
    return starts


def _index_to_line(starts: list[int], pos: int) -> int:
    lo, hi = 0, len(starts) - 1
    while lo < hi:
        mid = (lo + hi + 1) // 2
        if starts[mid] <= pos:
            lo = mid
        else:
            hi = mid - 1
    return lo + 1


def _find_matching(text: str, open_idx: int) -> int:
    pairs = {"(": ")", "[": "]", "{": "}"}
    opening = text[open_idx]
    closing = pairs[opening]
    depth = 0
    for i in range(open_idx, len(text)):
        if text[i] == opening:
            depth += 1
        elif text[i] == closing:
            depth -= 1
            if depth == 0:
                return i
    return -1


def _split_top_level(text: str) -> list[tuple[int, int]]:
    """Return spans of comma-separated items at bracket depth zero."""
    spans: list[tuple[int, int]] = []
    start = 0
    depth = 0
    for i, ch in enumerate(text):
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth = max(0, depth - 1)
        elif ch == "," and depth == 0:
            spans.append((start, i))
            start = i + 1
    if text[start:].strip():
        spans.append((start, len(text)))
    return spans


def _clean_entry(text: str) -> str:
    return " ".join(text.split()).strip().rstrip(",").strip()


def _preceding_comments(
    lines: list[str], line_no: int, max_lines: int = 30
) -> list[str]:
    """Collect the comment block immediately before a declaration line."""
    collected: list[str] = []
    idx = line_no - 2  # zero-based index of the previous line
    blanks = 0
    while idx >= 0 and len(collected) < max_lines:
        line = lines[idx]
        stripped = line.strip()
        if not stripped:
            blanks += 1
            if blanks > 1 and collected:
                break
            idx -= 1
            continue
        if stripped.startswith("`"):
            # Preprocessor guards are transparent to doc association.
            idx -= 1
            continue
        if stripped.startswith("//"):
            collected.append(stripped)
            blanks = 0
            idx -= 1
            continue
        if stripped.startswith("*") or stripped.endswith("*/") or stripped.startswith("/*"):
            collected.append(stripped)
            blanks = 0
            idx -= 1
            continue
        break
    collected.reverse()
    return collected


def _trailing_comment(
    comments: dict[int, list[tuple[int, str]]], line: int, after_col: int
) -> list[str]:
    values = []
    for col, text in comments.get(line, []):
        if col >= after_col:
            values.append(text.strip())
    return values


def _conditional_directive(line: str) -> tuple[str, str] | None:
    match = re.match(r"^\s*`(ifdef|ifndef|elsif|else|endif)\b\s*(.*)$", line)
    if not match:
        return None
    return match.group(1), match.group(2).strip()


# ---------------------------------------------------------------------------
# Module parsing


def _parse_params(
    region: str, region_start: int, all_lines: list[str], starts: list[int],
    comments: dict[int, list[tuple[int, str]]]
) -> list[Param]:
    params: list[Param] = []
    if not region.strip():
        return params
    cond_stack: list[str] = []
    current_group: str | None = None
    # Iterate line by line so preprocessor directives can be tracked and
    # removed before splitting the remaining text into comma-separated items.
    filtered: list[str] = []
    line_cond: list[str] = []
    offset = 0
    for raw_line in region.splitlines(keepends=True):
        directive = _conditional_directive(raw_line)
        if directive:
            kind, value = directive
            if kind in {"ifdef", "ifndef"}:
                cond_stack.append(("!" if kind == "ifndef" else "") + value)
            elif kind == "elsif" and cond_stack:
                cond_stack[-1] = value
            elif kind == "endif" and cond_stack:
                cond_stack.pop()
            filtered.append(" " * len(raw_line.rstrip("\n")) + ("\n" if raw_line.endswith("\n") else ""))
        else:
            filtered.append(raw_line)
        line_cond.append(" && ".join(cond_stack))
        offset += len(raw_line)
    text = "".join(filtered)
    if not text.strip():
        return params
    base_line = _index_to_line(starts, region_start)
    for start, end in _split_top_level(text):
        entry = _clean_entry(text[start:end])
        if not entry:
            continue
        entry_pos = region_start + start + (len(text[start:end]) - len(text[start:end].lstrip()))
        entry_line = _index_to_line(starts, entry_pos)
        cond = line_cond[min(entry_line - base_line, len(line_cond) - 1)] if line_cond else ""
        lead = _preceding_comments(all_lines, entry_line)
        lead_doc = parse_doc(lead)
        if lead_doc.group_close:
            current_group = None
            lead_doc.group_close = False
            lead = []
            lead_doc = Doc()
        if lead_doc.group is not None:
            current_group = lead_doc.group
            if lead_doc.group_open:
                lead_doc.group_open = False
        if not lead_doc.brief and not lead_doc.details:
            tail = _trailing_comment(comments, entry_line, 0)
            lead_doc = parse_doc(tail)
        match = re.match(r"^parameter\b\s*(.*)$", entry, re.IGNORECASE)
        if not match:
            continue
        body = match.group(1).strip()
        default = ""
        if "=" in body:
            body, default = body.split("=", 1)
            default = default.strip()
        body = body.strip()
        ids = list(IDENT_RE.finditer(body))
        if not ids:
            continue
        name_match = ids[-1]
        name = name_match.group(0)
        type_text = body[: name_match.start()].strip()
        # Drop unpacked dimensions attached to the name.
        type_text = re.sub(r"\s+", " ", type_text)
        params.append(
            Param(
                name=name,
                type=type_text or "parameter",
                default=default,
                doc=lead_doc,
                conditional=cond,
                line=entry_line,
            )
        )
    return params


def _parse_ports(
    region: str, region_start: int, all_lines: list[str], starts: list[int],
    comments: dict[int, list[tuple[int, str]]]
) -> list[Port]:
    ports: list[Port] = []
    if not region.strip():
        return ports
    cond_stack: list[str] = []
    current_group: str | None = None
    filtered: list[str] = []
    line_cond: list[str] = []
    for raw_line in region.splitlines(keepends=True):
        directive = _conditional_directive(raw_line)
        if directive:
            kind, value = directive
            if kind in {"ifdef", "ifndef"}:
                cond_stack.append(("!" if kind == "ifndef" else "") + value)
            elif kind == "elsif" and cond_stack:
                cond_stack[-1] = value
            elif kind == "endif" and cond_stack:
                cond_stack.pop()
            filtered.append(" " * len(raw_line.rstrip("\n")) + ("\n" if raw_line.endswith("\n") else ""))
        else:
            filtered.append(raw_line)
        line_cond.append(" && ".join(cond_stack))
    text = "".join(filtered)
    if not text.strip():
        return ports
    base_line = _index_to_line(starts, region_start)
    direction = ""
    type_text = ""
    for start, end in _split_top_level(text):
        raw_item = text[start:end]
        entry = _clean_entry(raw_item)
        if not entry:
            continue
        entry_pos = region_start + start + (len(raw_item) - len(raw_item.lstrip()))
        entry_line = _index_to_line(starts, entry_pos)
        cond = line_cond[min(entry_line - base_line, len(line_cond) - 1)] if line_cond else ""

        lead = _preceding_comments(all_lines, entry_line)
        lead_doc = parse_doc(lead)
        if lead_doc.group_close:
            current_group = None
            lead_doc = Doc()
        if lead_doc.group is not None:
            current_group = lead_doc.group
            # The group marker documents the members; it is not the first
            # port's individual description.
            lead_doc = Doc()
        tail = _trailing_comment(comments, entry_line, 0)
        tail_doc = parse_doc(tail)
        if tail_doc.brief or tail_doc.details:
            lead_doc = tail_doc
        elif lead_doc.group is not None and not lead_doc.brief:
            lead_doc.brief = current_group or ""

        match = re.match(r"^(input|output|inout|ref)\b\s*(.*)$", entry, re.IGNORECASE)
        if match:
            direction = match.group(1).lower()
            body = match.group(2).strip()
        else:
            body = entry
        # A port default value is not legal for these modules, but tolerate it.
        if "=" in body:
            body = body.split("=", 1)[0].strip()
        ids = list(IDENT_RE.finditer(body))
        if not ids:
            continue
        name_match = ids[-1]
        name = name_match.group(0)
        item_type = body[: name_match.start()].strip()
        # Unpacked dimension after the name is part of the type display.
        trailing = body[name_match.end() :].strip()
        if item_type:
            type_text = item_type
        if trailing:
            type_text = f"{type_text} {trailing}".strip()
        ports.append(
            Port(
                name=name,
                direction=direction,
                type=type_text,
                doc=lead_doc,
                conditional=cond,
                line=entry_line,
                group=current_group,
            )
        )
        # Any non-group leading comment documents only this declaration.
        if lead_doc.group is None:
            lead_doc = Doc()
    return ports


def parse_module(src: str, path: Path, module_pos: int, starts: list[int]) -> Module | None:
    all_lines = src.splitlines()
    cleaned, comments = _blank_comments(src)
    line_no = _index_to_line(starts, module_pos)
    header_start = line_no - 1
    # Find the nearest code-free comment block immediately above the module.
    header_start = max(0, header_start)
    module_doc = parse_doc(_preceding_comments(src.splitlines(), line_no))
    if not module_doc.raw:
        module_doc = Doc()

    # Locate the parameter and port parentheses.
    name_match = re.match(r"module\s+(\w+)", cleaned[module_pos:])
    if not name_match:
        return None
    name = name_match.group(1)
    pos = module_pos + name_match.end()
    end_of_decl = cleaned.find(";", pos)
    if end_of_decl < 0:
        raise ParseError(f"{path}: unterminated module declaration for {name}")
    first_paren = cleaned.find("(", pos, end_of_decl)
    params: list[Param] = []
    ports_region = ""
    ports_start = 0
    if first_paren < 0:
        ports_region = ""
    elif cleaned[pos:first_paren].strip() == "#":
        close = _find_matching(cleaned, first_paren)
        if close < 0:
            raise ParseError(f"{path}: unterminated parameter list for {name}")
        params = _parse_params(
            cleaned[first_paren + 1 : close], first_paren + 1, all_lines, starts, comments
        )
        second = cleaned.find("(", close + 1, end_of_decl)
        if second >= 0:
            close2 = _find_matching(cleaned, second)
            ports_region = cleaned[second + 1 : close2]
            ports_start = second + 1
    else:
        close = _find_matching(cleaned, first_paren)
        ports_region = cleaned[first_paren + 1 : close]
        ports_start = first_paren + 1

    ports = _parse_ports(ports_region, ports_start, all_lines, starts, comments)
    instantiates = _find_instantiations(cleaned, pos, name)
    return Module(
        name=name,
        path=path,
        doc=module_doc,
        params=params,
        ports=ports,
        instantiates=instantiates,
        line=line_no,
    )


def _find_instantiations(cleaned: str, start: int, own_name: str) -> list[str]:
    body_end = cleaned.find("endmodule", start)
    if body_end < 0:
        body_end = len(cleaned)
    body = cleaned[start:body_end]
    names: list[str] = []
    pattern = re.compile(r"\b([A-Za-z_]\w*)\s+(?:#\s*\([^;]*?\)\s*)?(u_[A-Za-z0-9_]+)\s*\(")
    for match in pattern.finditer(body):
        name = match.group(1)
        if name in {"module", "if", "else", "begin", "end", "case", "for", "genvar", "assign",
                    "always", "always_ff", "always_comb", "initial", "final", "assert", "assume",
                    "cover", "return", "input", "output", "inout", "logic", "wire", "reg"}:
            continue
        if name != own_name and name not in names:
            names.append(name)
    return names


def _first_file_doc(src: str) -> Doc:
    lines = src.splitlines()
    block: list[str] = []
    for line in lines:
        stripped = line.strip()
        if not stripped:
            if block:
                continue
            else:
                continue
        if stripped.startswith("//") or stripped.startswith("/*") or stripped.startswith("*"):
            block.append(stripped)
            continue
        break
    return parse_doc(block)


def parse_source(path: Path) -> SourceFile:
    src = path.read_text(encoding="utf-8")
    file_doc = _first_file_doc(src)
    cleaned, _ = _blank_comments(src)
    starts = _line_starts(cleaned)
    modules: list[Module] = []
    for match in re.finditer(r"\bmodule\s+(\w+)", cleaned):
        module = parse_module(src, path, match.start(), starts)
        if module is not None:
            modules.append(module)
    return SourceFile(path=path, doc=file_doc, modules=modules)


# ---------------------------------------------------------------------------
# Rendering


def _md_escape(text: str) -> str:
    return text.replace("|", "\\|").replace("\n", " ")


def _link_modules(text: str, modules: dict[str, Path]) -> str:
    if not modules:
        return text
    names = sorted(modules, key=len, reverse=True)
    pattern = re.compile(r"\b(" + "|".join(re.escape(n) for n in names) + r")\b")

    def repl(match: re.Match[str]) -> str:
        name = match.group(1)
        return f"[`{name}`]({name}.md)"

    return pattern.sub(repl, text)


def _render_doc(doc: Doc, modules: dict[str, Path]) -> str:
    parts: list[str] = []
    if doc.brief:
        parts.append(_link_modules(doc.brief, modules))
    for paragraph in doc.details:
        if paragraph:
            parts.append(_link_modules(paragraph, modules))
    for note in doc.notes:
        parts.append(f"> **Note:** {_link_modules(note, modules)}")
    for see in doc.see:
        parts.append(f"> **See also:** {_link_modules(see, modules)}")
    return "\n\n".join(parts)


def _relative_source(path: Path, out_dir: Path) -> str:
    try:
        rel = path.resolve().relative_to(Path.cwd().resolve())
        prefix = Path(*[".."] * len(out_dir.resolve().relative_to(Path.cwd().resolve()).parts))
        return str(prefix / rel)
    except ValueError:
        return str(path)


def _source_label(path: Path) -> str:
    try:
        return str(path.resolve().relative_to(Path.cwd().resolve()))
    except ValueError:
        return str(path)


def render_module(module: Module, out_dir: Path, modules: dict[str, Path]) -> str:
    lines: list[str] = []
    lines.append(f"# `{module.name}`")
    lines.append("")
    lines.append(
        f"**Source:** [`{_source_label(module.path)}`]"
        f"({_relative_source(module.path, out_dir)})"
    )
    lines.append("")
    if module.doc.brief:
        lines.append(f"**Purpose.** {_link_modules(module.doc.brief, modules)}")
        lines.append("")
    if module.doc.details:
        lines.append("## Description")
        lines.append("")
        lines.extend(_link_modules(p, modules) for p in module.doc.details if p)
        lines.append("")
    for note in module.doc.notes:
        lines.append(f"> **Note:** {_link_modules(note, modules)}")
        lines.append("")
    if module.doc.see:
        lines.append("**See also:** " + ", ".join(_link_modules(s, modules) for s in module.doc.see))
        lines.append("")

    if module.params:
        lines.append("## Parameters")
        lines.append("")
        lines.append("| Name | Type | Default | Description |")
        lines.append("| --- | --- | --- | --- |")
        for param in module.params:
            desc = _md_escape(param.description) or "—"
            cond = f" (only with `{param.conditional}`)" if param.conditional else ""
            lines.append(
                f"| `{param.name}` | `{_md_escape(param.type)}` | `{_md_escape(param.default) or '—'}` | {desc}{cond} |"
            )
        lines.append("")

    if module.ports:
        lines.append("## Ports")
        lines.append("")
        grouped: list[tuple[str | None, list[Port]]] = []
        for port in module.ports:
            key = port.group
            if grouped and grouped[-1][0] == key:
                grouped[-1][1].append(port)
            else:
                grouped.append((key, [port]))
        for group, ports in grouped:
            if group:
                lines.append(f"### {group}")
                lines.append("")
            else:
                lines.append("### Ungrouped")
                lines.append("")
            lines.append("| Name | Direction | Type | Description |")
            lines.append("| --- | --- | --- | --- |")
            for port in ports:
                desc = _md_escape(port.description) or "—"
                cond = f" (`{port.conditional}` only)" if port.conditional else ""
                lines.append(
                    f"| `{port.name}` | `{port.direction}` | `{_md_escape(port.type)}` | {desc}{cond} |"
                )
            lines.append("")

    if module.instantiates:
        lines.append("## Instantiates")
        lines.append("")
        for child in module.instantiates:
            if child in modules:
                lines.append(f"- [`{child}`]({child}.md)")
            else:
                lines.append(f"- `{child}`")
        lines.append("")
    return "\n".join(lines)


def render_index(sources: list[SourceFile], modules: dict[str, Path]) -> str:
    lines = ["# RTL module reference", ""]
    lines.append(
        "Generated from the SystemVerilog doc comments by "
        "`scripts/gen_rtl_docs.py`. Do not edit these pages by hand; edit the "
        "module headers in `rtl/` and run `make docs`."
    )
    lines.append("")
    by_dir: dict[str, list[Module]] = {}
    for source in sources:
        for module in source.modules:
            by_dir.setdefault(str(module.path.parent), []).append(module)
    for directory in sorted(by_dir):
        lines.append(f"## `{directory}/`")
        lines.append("")
        lines.append("| Module | Purpose |")
        lines.append("| --- | --- |")
        for module in sorted(by_dir[directory], key=lambda m: m.name):
            brief = _md_escape(module.doc.brief) or "—"
            lines.append(f"| [`{module.name}`]({module.name}.md) | {brief} |")
        lines.append("")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Coverage checking


def check_source(source: SourceFile) -> list[str]:
    errors: list[str] = []
    if not source.doc.file:
        errors.append(f"{source.path}: missing `@file` in the file header")
    elif Path(source.doc.file).name != source.path.name:
        errors.append(
            f"{source.path}: `@file {source.doc.file}` does not match {source.path.name}"
        )
    if not source.doc.brief:
        errors.append(f"{source.path}: missing `@brief` in the file header")
    if source.path.suffix == ".sv" and not source.modules:
        errors.append(f"{source.path}: no module declaration found")
    for module in source.modules:
        where = f"{source.path}:{module.line} ({module.name})"
        if not module.doc.brief:
            errors.append(f"{where}: missing module `@brief`")
        if not module.doc.details:
            errors.append(f"{where}: missing module `@details`")
        for param in module.params:
            if not param.description and not param.doc.group:
                errors.append(f"{where}: parameter `{param.name}` has no doc comment")
        for port in module.ports:
            if not port.description and not port.group:
                errors.append(f"{where}: port `{port.name}` has no doc comment")
    return errors


# ---------------------------------------------------------------------------
# Entry point


def discover(root: Path) -> list[Path]:
    paths = sorted(root.glob("**/*.sv")) + sorted(root.glob("**/*.svh"))
    return [p for p in paths if p.is_file()]


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path.cwd(), help="project root")
    parser.add_argument("--out", type=Path, default=None, help="output directory")
    parser.add_argument("--check", action="store_true", help="only verify doc coverage")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    rtl = root / RTL_DIR
    paths = discover(rtl)
    if not paths:
        print(f"error: no RTL sources under {rtl}", file=sys.stderr)
        return 2

    sources: list[SourceFile] = []
    failures: list[str] = []
    for path in paths:
        try:
            source = parse_source(path)
        except ParseError as exc:
            failures.append(str(exc))
            continue
        sources.append(source)
        failures.extend(check_source(source))

    if args.check:
        if failures:
            for failure in failures:
                print(failure, file=sys.stderr)
            print(f"\n{len(failures)} documentation problem(s) found.", file=sys.stderr)
            return 1
        if not args.quiet:
            modules = sum(len(s.modules) for s in sources)
            print(f"RTL documentation check passed ({len(sources)} files, {modules} modules).")
        return 0

    out_dir = (args.out or (root / DEFAULT_OUT)).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    module_map = {m.name: m.path for s in sources for m in s.modules}
    for old in out_dir.glob("*.md"):
        old.unlink()
    for source in sources:
        for module in source.modules:
            (out_dir / f"{module.name}.md").write_text(
                render_module(module, out_dir, module_map), encoding="utf-8"
            )
    (out_dir / "index.md").write_text(render_index(sources, module_map), encoding="utf-8")
    if not args.quiet:
        modules = sum(len(s.modules) for s in sources)
        print(f"Wrote {modules} module page(s) to {out_dir}")
    for failure in failures:
        print(f"warning: {failure}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
