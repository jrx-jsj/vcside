#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prints TinyELF Basic's keyword table for src/tinyelf_program.cpp (kKeywords).

TinyELF's lexer tries its keywords in the order of keyword[] in main.c and stores each as
the matching value of tokens[]; both arrays depend on the build's #defines, so they are
read from main.c as the compiler sees it (the preprocessor of the Arm GNU Toolchain, with
the Makefile's flags).

    python3 tools/tinyelf_keywords.py <TinyELF-Basic sources> [path/to/arm-none-eabi-gcc] > table.txt

The sources are Al_Nafuur's repository (github.com/Al-Nafuur/TinyELF-Basic) at the release
VCSIDE follows (tinyElfVersion() in src/tinyelf_program.cpp).
"""
import os
import re
import subprocess
import sys

if len(sys.argv) < 2:
    sys.exit(__doc__)
sources = sys.argv[1]
compiler = sys.argv[2] if len(sys.argv) > 2 else "arm-none-eabi-gcc"
preprocessed = subprocess.run([compiler, "-E", "-march=armv7-m", "-fsingle-precision-constant", "main.c"],
                              cwd=sources, check=True, capture_output=True, text=True).stdout

strings = dict(re.findall(r'const char (s\w+)\[\]\s*=\s*"((?:[^"\\]|\\.)*)"\s*;', preprocessed))


def array(declaration):
    match = re.search(r"const " + declaration + r"\[\]\s*=\s*\{(.*?)\};", preprocessed, re.S)
    body = re.sub(r"#.*", "", match.group(1))
    return [item.strip() for item in body.split(",") if item.strip()]


words = [word for word in array(r"char\* const keyword") if word != "0"]
values = [int(value) for value in array(r"token_t tokens")]
assert values[-1] == 0 and len(values) - 1 == len(words), (len(values), len(words))

entries = ['{"%s", %d}' % (strings[word], value) for word, value in zip(words, values)]
line = "   "
for entry in entries:
    if len(line) + len(entry) + 2 > 118:
        print(line.rstrip())
        line = "   "
    line += " " + entry + ","
print(line.rstrip())
