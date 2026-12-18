#!/usr/bin/env python3
"""The translation files.

    python tools/make_lang.py                     writes Lang/en.json from src/Strings.inc
    python tools/make_lang.py --check             fails if en.json is out of date (CI)
    python tools/make_lang.py --report fr.json    what a translation still leaves in English
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EN = os.path.join(ROOT, "dist/Data/F4SE/Plugins/MangaReader/Lang/en.json")


def lines():
    text = open(os.path.join(ROOT, "src/Strings.inc"), encoding="utf-8").read()
    return {k: json.loads(f'"{v}"') for k, v in re.findall(r'^LINE\("([^"]+)", "((?:[^"\\]|\\.)*)"\)$', text, re.M)}


def main():
    en = lines()
    text = json.dumps(en, ensure_ascii=False, indent=2) + "\n"
    used = set()
    for name in os.listdir(os.path.join(ROOT, "src")):
        if name.endswith(".cpp"):
            used |= set(re.findall(r'"((?:library|reader|hud|menu)\.[a-z.]+)"', open(os.path.join(ROOT, "src", name), encoding="utf-8").read()))
    if used != set(en):
        sys.exit(f"used but not in Strings.inc: {sorted(used - set(en))}; in Strings.inc but not used: {sorted(set(en) - used)}")
    if len(sys.argv) > 2 and sys.argv[1] == "--report":
        theirs = json.load(open(sys.argv[2], encoding="utf-8-sig"))
        marks = lambda t: sorted(re.findall(r"\{\w+\}", t))
        for k, v in en.items():
            if not theirs.get(k):
                print("still English:", k)
            elif marks(theirs[k]) != marks(v):
                print("different {words}:", k)
        for k in theirs.keys() - en.keys():
            print("no such line:", k)
    elif "--check" in sys.argv:
        if open(EN, encoding="utf-8").read() != text:
            sys.exit("en.json is out of date: run tools/make_lang.py")
        print(len(en), "lines, en.json up to date")
    else:
        open(EN, "w", encoding="utf-8", newline="\n").write(text)
        print("wrote", len(en), "lines")


main()
