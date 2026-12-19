"""Strict, auditable source extraction for offline fixture runners.

Boundaries are allowlisted and unique by default. A legacy boundary with known
multiple occurrences must declare both its expected count and occurrence index;
missing, duplicate, reversed, empty, and out-of-range extractions fail closed.
"""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
from typing import Iterable


class ExtractionError(RuntimeError):
    pass


@dataclass(frozen=True)
class Boundary:
    marker: str
    occurrence: int = 0
    expected: int = 1


@dataclass(frozen=True)
class Extraction:
    name: str
    text: str
    start: int
    end: int

    @property
    def sha256(self) -> str:
        return hashlib.sha256(self.text.encode("utf-8")).hexdigest()

    def metadata(self) -> dict:
        return {
            "sha256": self.sha256,
            "start": self.start,
            "end": self.end,
            "characters": len(self.text),
        }


def decode_source(path: Path) -> str:
    text = path.read_bytes().decode("utf-8-sig", errors="strict").replace("\r\n", "\n")
    if "\r" in text:
        raise ExtractionError(f"{path}: bare CR is not accepted")
    return text


def _lex(text: str) -> bytearray:
    # 0 = code, 1 = literal/comment, 2 = start of a standalone line comment.
    kinds = bytearray(len(text))
    state = "normal"
    index = 0
    while index < len(text):
        char = text[index]
        following = text[index + 1] if index + 1 < len(text) else ""
        if state != "normal":
            kinds[index] = 1
        if state == "line_comment":
            if char == "\n" and text[index - 1] != "\\":
                state = "normal"
            index += 1
            continue
        if state == "block_comment":
            if char == "*" and following == "/":
                state = "normal"
                kinds[index + 1:index + 2] = b"\x01"
                index += 2
            else:
                index += 1
            continue
        if state in ("string", "character"):
            if char == "\\":
                kinds[index + 1:index + 2] = b"\x01"
                index += 2
                continue
            if (state == "string" and char == '"') or (state == "character" and char == "'"):
                state = "normal"
            index += 1
            continue
        if char == "/" and following == "/":
            standalone = not text[text.rfind("\n", 0, index) + 1:index].strip()
            kinds[index:index+2] = bytes((2 if standalone else 1, 1))
            state = "line_comment"
            index += 2
            continue
        if char == "/" and following == "*":
            kinds[index:index+2] = b"\x01\x01"
            state = "block_comment"
            index += 2
            continue
        if char == '"':
            kinds[index] = 1
            state = "string"
            index += 1
            continue
        if char == "'":
            if index and text[index-1].isdigit() and following.isdigit():
                index += 1
                continue
            kinds[index] = 1
            state = "character"
            index += 1
            continue
        if char == "R" and following == '"':
            raise ExtractionError("raw string literals are not accepted by the fixture brace scanner")
        index += 1
    if state not in ("normal", "line_comment"):
        raise ExtractionError("unclosed comment or literal")
    return kinds


def _function_end(text: str, opening: int, kinds: bytearray) -> int:
    depth = 0
    for index in range(opening, len(text)):
        if kinds[index]:
            continue
        char = text[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return index + 1
            if depth < 0:
                raise ExtractionError("unbalanced closing brace in extracted function")
    raise ExtractionError("unclosed function, comment, or literal in extracted source")


class SourceExtractor:
    def __init__(self, text: str, allowed_names: Iterable[str]):
        self.text = text
        self.kinds = _lex(text)
        self.allowed_names = frozenset(allowed_names)
        if not self.allowed_names:
            raise ExtractionError("extraction allowlist is empty")
        self._extractions: dict[str, Extraction] = {}

    def position(self, boundary: Boundary, *, scope_start: int = 0, label: str) -> int:
        if not boundary.marker:
            raise ExtractionError(f"{label}: empty boundary marker")
        if boundary.expected < 1 or boundary.occurrence < 0:
            raise ExtractionError(f"{label}: invalid occurrence declaration")
        if scope_start < 0 or scope_start > len(self.text):
            raise ExtractionError(f"{label}: invalid search scope")
        positions = []
        found = self.text.find(boundary.marker, scope_start)
        while found >= 0:
            anchor = found + len(boundary.marker) - len(boundary.marker.lstrip())
            expected_kind = 2 if boundary.marker.lstrip().startswith("//") else 0
            if anchor < len(self.text) and self.kinds[anchor] == expected_kind:
                positions.append(found)
            found = self.text.find(boundary.marker, found + len(boundary.marker))
        if len(positions) != boundary.expected:
            raise ExtractionError(
                f"{label}: expected {boundary.expected} occurrence(s) of {boundary.marker!r}, "
                f"found {len(positions)}"
            )
        if boundary.occurrence >= len(positions):
            raise ExtractionError(f"{label}: occurrence index is outside the declared boundaries")
        return positions[boundary.occurrence]

    def add(self, name: str, start: int, end: int) -> Extraction:
        if name not in self.allowed_names:
            raise ExtractionError(f"unknown extraction name: {name}")
        if name in self._extractions:
            raise ExtractionError(f"duplicate extraction name: {name}")
        if start < 0 or end > len(self.text) or start >= end:
            raise ExtractionError(f"{name}: empty, reversed, or out-of-range extraction [{start}, {end})")
        extraction = Extraction(name, self.text[start:end], start, end)
        self._extractions[name] = extraction
        return extraction

    def region(
        self,
        name: str,
        start: Boundary,
        end: Boundary | None,
        *,
        start_offset: int = 0,
        end_offset: int = 0,
    ) -> Extraction:
        start_position = self.position(start, label=f"{name} start") + start_offset
        if end is None:
            if end_offset:
                raise ExtractionError(f"{name}: EOF extraction cannot have an end offset")
            end_position = len(self.text)
        else:
            end_position = self.position(end, scope_start=start_position, label=f"{name} end") + end_offset
        return self.add(name, start_position, end_position)

    def function(self, name: str, signature: str) -> Extraction:
        if not signature.endswith("{"):
            raise ExtractionError(f"{name}: function signature must include its opening brace")
        start = self.position(Boundary(signature), label=f"{name} signature")
        end = self.block_end(start + len(signature) - 1)
        return self.add(name, start, end)

    def block_end(self, opening: int) -> int:
        if self.text[opening] != "{" or self.kinds[opening]:
            raise ExtractionError("expected opening brace in code")
        return _function_end(self.text, opening, self.kinds)

    def finish(self, approval: str | None = None) -> dict[str, Extraction]:
        missing = self.allowed_names - self._extractions.keys()
        if missing:
            raise ExtractionError("allowed extractions were not produced: " + ", ".join(sorted(missing)))
        if approval is not None:
            approved = json.loads(Path(__file__).with_name("fixture_sha256.json").read_text(encoding="utf-8"))
            actual = {name: item.sha256 for name, item in self._extractions.items()}
            if approved.get(approval) != actual:
                raise ExtractionError(f"{approval}: extracted source differs from approved SHA-256: {actual}")
        return dict(self._extractions)

    def metadata(self) -> dict:
        return {name: item.metadata() for name, item in self._extractions.items()}
