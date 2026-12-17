"""Check that every interface string has a Ukrainian translation.

Interface text is passed to tx() or to helpers in main.cpp that call it
(action, tip, addMenu, heading, toolButton), or marked with TX_NOOP().
Usage: python translations.py [--list]
"""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parent.parent
literal = r'"(?:[^"\\]|\\.)*"'
concatenated = rf'((?:\s*{literal})+)'
patterns = [
    re.compile(rf'\b(?:tx|TX_NOOP)\({concatenated}\s*\)'),
    re.compile(rf'\b(?:action|tip|toolButton)\([^;"]*?,{concatenated}\s*[,)]'),
    re.compile(rf'\b(?:addMenu)\([^;"]*?,{concatenated}\s*\)'),
    re.compile(rf'\bheading\({concatenated}\s*\)'),
]


def decode(chunk):
    # Compare the C++ spelling, escapes included. Adjacent literals are joined.
    return ''.join(part[1:-1] for part in re.findall(literal, chunk))


def sources():
    found = {}
    for path in sorted(root.glob('*.cpp')):
        if path.name == 'translations_uk.cpp':
            continue
        code = path.read_text(encoding='utf-8')
        for pattern in patterns:
            for match in pattern.finditer(code):
                text = decode(match.group(1))
                if text.strip() and text not in ('+',):
                    found.setdefault(text, path.name)
    return found


def translations():
    code = (root / 'translations_uk.cpp').read_text(encoding='utf-8')
    pairs = re.findall(rf'QStringLiteral\({concatenated}\s*\)\s*,\s*QStringLiteral\({concatenated}\s*\)', code)
    return {decode(key): decode(value) for key, value in pairs}


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    texts = sources()
    known = translations()
    if '--list' in sys.argv:
        for text in texts:
            print(repr(text))
        return 0
    missing = [text for text in texts if text not in known]
    unused = [text for text in known if text not in texts]
    placeholders = [text for text in texts if text in known
                    and sorted(re.findall(r'%L?\d', text)) != sorted(re.findall(r'%L?\d', known[text]))]
    for text in missing:
        print(f'missing translation ({texts[text]}): {text!r}')
    for text in placeholders:
        print(f'placeholders differ: {text!r} -> {known[text]!r}')
    for text in unused:
        print(f'unused translation: {text!r}')
    print(f'{len(texts)} interface strings, {len(known)} translations')
    return 1 if missing or placeholders else 0


if __name__ == '__main__':
    sys.exit(main())
