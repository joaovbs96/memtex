# SPDX-License-Identifier: Apache-2.0
# Copyright 2025-2026 João Vítor Silva
"""The code blocks of the documentation are copies of tested files.

Every ```python, ```cpp, ```cmake and ```usda block in README.md, docs/ and
examples/README.md is preceded by a comment naming its source:

    <!-- snippet: examples/snippets/quickstart.py -->

The block must equal the region of that file between the lines ``[doc]`` and
``[/doc]`` (in a comment of the file's language), dedented. The files are
built or run by their own tests.
"""

import pathlib
import re
import textwrap

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[2]
DOCUMENTS = [ROOT / "README.md", ROOT / "examples" / "README.md"] + sorted((ROOT / "docs").glob("*.md"))
CHECKED = {"python", "cpp", "cmake", "usda"}
MARKER = re.compile(r"^<!-- snippet: (\S+) -->$")
FENCE = re.compile(r"^```(\w*)$")


def blocks(document):
    """(line number, language, code, source path or None) of each fenced block."""
    lines = document.read_text(encoding="utf-8").splitlines()
    i = 0
    while i < len(lines):
        match = FENCE.match(lines[i])
        if not match:
            i += 1
            continue
        start, language = i, match.group(1)
        i += 1
        body = []
        while i < len(lines) and lines[i] != "```":
            body.append(lines[i])
            i += 1
        marker = MARKER.match(lines[start - 1]) if start > 0 else None
        yield start + 1, language, "\n".join(body), marker.group(1) if marker else None
        i += 1


def region(path):
    """The dedented text between the [doc] and [/doc] lines of a file."""
    lines = path.read_text(encoding="utf-8").splitlines()
    begin = [i for i, line in enumerate(lines) if line.strip() in ("// [doc]", "# [doc]")]
    end = [i for i, line in enumerate(lines) if line.strip() in ("// [/doc]", "# [/doc]")]
    assert len(begin) == 1 and len(end) == 1 and begin[0] < end[0], "%s: needs one [doc] ... [/doc] region" % path
    return textwrap.dedent("\n".join(lines[begin[0] + 1:end[0]]))


CASES = [(doc, line, language, code, source) for doc in DOCUMENTS for line, language, code, source in blocks(doc)]


def test_documents_have_blocks():
    assert any(language in CHECKED for _, _, language, _, _ in CASES)


@pytest.mark.parametrize("doc,line,language,code,source", CASES,
                         ids=["%s:%d" % (c[0].relative_to(ROOT).as_posix(), c[1]) for c in CASES])
def test_block_matches_its_source(doc, line, language, code, source):
    if language not in CHECKED:
        assert source is None, "only %s blocks name a source" % sorted(CHECKED)
        return
    assert source, "a ```%s block needs a <!-- snippet: <file> --> line before it" % language
    path = ROOT / source
    assert path.is_file(), "%s does not exist" % source
    assert code == region(path), "the block differs from the [doc] region of %s" % source
