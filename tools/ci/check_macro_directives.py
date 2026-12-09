#!/usr/bin/env python3
"""Fail on two MSVC-only compile errors that GCC and Clang do not report.

1. A preprocessor directive inside a macro argument.

A directive (#if, #ifdef, #endif, ...) inside the argument list of a function-like macro is
undefined behaviour. GCC and Clang accept it silently; MSVC fails with C2121 only after a long
Windows CI build (CI 48027718709, 48088863667). Typical case: #ifdef Q_OS_WIN inside a lambda
passed to QVERIFY(...). Fix: move the code into a named lambda defined before the macro.

A macro call is an ALL-CAPS identifier followed by '(' (QVERIFY, QTRY_COMPARE, Q_ASSERT, ...).
Comments, string and character literals and raw strings are skipped.

2. A Windows SDK lowercase macro used as a name: small (rpcndr.h: #define small char), hyper,
near, far (minwindef.h). MSVC replaces it and fails far from the cause, e.g. a test variable
`small` gave C2059 "syntax error: '.'" (CI 48195137632). Fix: choose another name.

Usage: python3 tools/ci/check_macro_directives.py [paths...]  (default: tracked C/C++ files)
"""
import re
import subprocess
import sys

MACRO = re.compile(r'[A-Z][A-Z0-9_]+$')
EXTS = ('.c', '.cc', '.cpp', '.cxx', '.h', '.hh', '.hpp')


def scan(text):
    """Yield (line, macro) for each directive line inside a macro argument list."""
    stack = []  # one entry per open '(': name of the macro it opens, or None
    i, n, line, bol = 0, len(text), 1, True
    while i < n:
        c = text[i]
        if c == '\n':
            line, bol = line + 1, True
            i += 1
            continue
        if c in ' \t\r':
            i += 1
            continue
        if bol and c == '#':
            macros = [m for m in stack if m]
            if macros:
                yield line, macros[-1]
            # skip the directive with its continuation lines
            while i < n and text[i] != '\n':
                if text[i] == '\\' and i + 1 < n and text[i + 1] == '\n':
                    line += 1
                    i += 1
                i += 1
            continue
        bol = False
        if text.startswith('//', i):
            while i < n and text[i] != '\n':
                i += 1
            continue
        if text.startswith('/*', i):
            end = text.find('*/', i + 2)
            end = n if end < 0 else end + 2
            line += text.count('\n', i, end)
            i = end
            continue
        m = re.match(r'(?:u8|[uUL])?R"([^(\s]{0,16})\(', text[i:i + 24])
        if m and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == '_')):
            close = ')' + m.group(1) + '"'
            end = text.find(close, i + m.end())
            end = n if end < 0 else end + len(close)
            line += text.count('\n', i, end)
            i = end
            continue
        if c in '"\'':
            j = i + 1
            while j < n and text[j] != c and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            i = j + 1
            continue
        if c == '(':
            j = i - 1
            while j >= 0 and text[j] in ' \t':
                j -= 1
            k = j
            while k >= 0 and (text[k].isalnum() or text[k] == '_'):
                k -= 1
            name = text[k + 1:j + 1]
            stack.append(name if MACRO.match(name) else None)
        elif c == ')' and stack:
            stack.pop()
        i += 1


# Upstream SavvyCAN files that use such a name and build today (no Windows header there); left
# as upstream wrote them.
UPSTREAM_NAMES_OK = {'unit_tests/test_log_notes.cpp'}
WINDOWS_MACROS = re.compile(r'\b(small|hyper|near|far)\b')


def code_only(text):
    """The text with comments and string/character literals blanked (newlines kept)."""
    out, i, n = [], 0, len(text)
    while i < n:
        if text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
        elif text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
        else:
            m = re.match(r'(?:u8|[uUL])?R"([^(\s]{0,16})\(', text[i:i + 24])
            if m and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == '_')):
                close = ')' + m.group(1) + '"'
                j = text.find(close, i + m.end())
                j = n if j < 0 else j + len(close)
            elif text[i] == '"' or (text[i] == "'" and not (i > 0 and text[i - 1].isalnum())):
                j = i + 1
                while j < n and text[j] != text[i] and text[j] != '\n':
                    j += 2 if text[j] == '\\' else 1
                j += 1
            else:
                out.append(text[i])
                i += 1
                continue
        out.append(''.join(c if c == '\n' else ' ' for c in text[i:j]))
        i = j
    return ''.join(out)


def windows_macro_names(text):
    """Yield (line, name) for each Windows SDK lowercase macro used in code."""
    code = code_only(text)
    for m in WINDOWS_MACROS.finditer(code):
        yield code.count('\n', 0, m.start()) + 1, m.group(1)


def main(argv):
    paths = argv or [p for p in subprocess.run(['git', 'ls-files'], capture_output=True, text=True,
                                               check=True).stdout.splitlines() if p.endswith(EXTS)]
    bad = 0
    for path in paths:
        try:
            with open(path, encoding='utf-8', errors='replace') as f:
                text = f.read()
        except OSError:
            continue
        for line, macro in scan(text):
            print(f'{path}:{line}: preprocessor directive inside {macro}(...) argument '
                  '(MSVC C2121); move the code into a named lambda before the macro')
            bad += 1
        for line, name in ([] if path.replace(chr(92), '/') in UPSTREAM_NAMES_OK else windows_macro_names(text)):
            print(f'{path}:{line}: "{name}" is a macro in the Windows SDK headers (MSVC fails here); '
                  'use another name')
            bad += 1
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
