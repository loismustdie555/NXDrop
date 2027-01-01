#!/usr/bin/env python3
"""NXDrop's languages. The English text in the source is the key; romfs/lang/CODE.json holds the translations.

romfs/lang/notes.txt are the sentences that are made deep inside the program and translated where they are shown; "{t}" in
them is a value that is translated, too. Names of games and files never go through that list.

languages.py keys          every text that wants translating, in the order of the source
languages.py check         are all files complete, with the same {} in them, and without leftovers? (part of release.sh)
languages.py seen FILE      the sentences that came up in the tests (NXD_SEEN=FILE): is each of them in notes.txt?
languages.py new CODE      an empty file to fill in, for a new language (then add it to languages() in core/lang.cpp and pc/Lang.cs)
languages.py merge CODE LIST   takes lines "number<TAB>text", numbered as `keys` prints them
"""
import glob, json, os, re, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STR = r'"((?:[^"\\]|\\.)*)"'
# Signs that the console's fonts surely have: the official set of each country.
SIGNS = {'zh-Hans': 'gb2312', 'zh-Hant': 'big5', 'ja': 'shift_jis', 'ko': 'euc_kr', 'ru': 'cp1251'}
FORMS = {'ja': 1, 'ko': 1, 'zh-Hans': 1, 'zh-Hant': 1, 'ru': 3}

def plain(s): return s.replace('\\n', '\n').replace('\\"', '"').replace('\\\\', '\\')

def keys():
    found = {}
    def add(k, where):
        k = plain(k)
        if k and k not in found: found[k] = where
    for f in sorted(glob.glob(ROOT + '/source/**/*.cpp', recursive=True)):
        t = open(f, encoding='utf-8').read(); n = os.path.basename(f)
        if n == 'lang.cpp': continue
        for m in re.finditer(r'\b(?:tr|trf|trn)\((?:[^()"]*(?:\([^()]*\))?[^()"]*\? )?' + STR + r'(?: : ' + STR + ')?', t):
            add(m.group(1), n)
            if m.group(2) is not None: add(m.group(2), n)
    t = open(ROOT + '/romfs/web/index.html', encoding='utf-8').read()
    for m in re.finditer(r'\b[TN]\((?:[^()"]*\?)?' + STR + r'(?::' + STR + ')?', t):
        add(m.group(1), 'web')
        if m.group(2) is not None: add(m.group(2), 'web')
    for f in ('Log.cs', 'Saves.cs', 'Switch.cs', 'Window.cs'):
        for m in re.finditer(r'Lang\.(?:T|N|Names)\(' + STR, open(ROOT + '/pc/' + f, encoding='utf-8').read()): add(m.group(1), 'pc')
    for l in open(ROOT + '/romfs/lang/notes.txt', encoding='utf-8').read().split('\n'): add(l.replace('\\', '\\\\'), 'notes')
    for u in ('B', 'KB', 'MB', 'GB', 'TB', '.', '{1} {2}, {3}', 'January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'): add(u, 'units')
    for k in ('\n', 'NXDrop', 'NXDrop Saves'): found.pop(k, None)
    return found

def slots(s):
    a = re.findall(r'\{(t|\d?)\}', s)
    numbered = [x for x in a if x.isdigit()]
    return sorted(range(1, len(a) + 1)) if not numbered else sorted({int(x) for x in numbered} | set(range(len(a) - len(numbered))))

def check():
    all_, bad = keys(), 0
    def say(*a):
        nonlocal bad
        bad += 1; print('  ', *a)
    for f in sorted(glob.glob(ROOT + '/romfs/lang/*.json')):
        code = os.path.basename(f)[:-5]; d = json.load(open(f, encoding='utf-8'))
        for k in all_:
            if k not in d: say(code, 'is missing:', repr(k)); continue
            v = d[k]
            if not v.strip(): say(code, 'is empty:', repr(k)); continue
            if v != v.strip() : say(code, 'has a space at an end:', repr(v))
            if '|' in k:
                if len(v.split('|')) != FORMS.get(code, 2): say(code, 'needs %d forms:' % FORMS.get(code, 2), repr(v))
                most = max(slots(x) for x in k.split('|'))
                for x in v.split('|'):
                    if [s for s in slots(x) if s not in most]: say(code, 'has other values:', repr(v))
                    if [s for s in most if s not in slots(x) and s != 1]: say(code, 'lost a value:', repr(v))
            elif slots(k) != slots(v): say(code, 'has other values:', repr(k), repr(v))
            if '|' in v and '|' not in k: say(code, 'has forms where none belong:', repr(v))
            odd = {c for c in v if ord(c) > 126 and not c.encode(SIGNS.get(code, 'cp1252'), 'ignore')}
            if odd: say(code, 'has signs that the console may not have:', ''.join(odd), repr(v))
            if k.count('\n') != v.count('\n'): say(code, 'has other lines:', repr(v))
        for k in d:
            if k not in all_: say(code, 'has a text that is no longer used:', repr(k))
    print('languages: %d texts in %d languages, %d faults' % (len(all_), len(glob.glob(ROOT + '/romfs/lang/*.json')) + 1, bad))
    return bad

def seen(file):
    """Does every sentence that came up in the tests have a translation?"""
    notes = [l for l in open(ROOT + '/romfs/lang/notes.txt', encoding='utf-8').read().split('\n') if l]
    exact = {n for n in notes if '{' not in n}
    pattern = [(n, re.compile('^' + re.sub(r'\\\{(t?)\\\}', lambda m: '(?P<t>.*?)' if m.group(1) else '(.*?)', re.escape(n)) + '$', re.S)) for n in notes if '{' in n]
    def known(s):
        if s in exact: return True
        for n, p in pattern:
            m = p.match(s)
            if m and ('t' not in m.groupdict() or known(m.group('t')) or not re.search('[a-z]', m.group('t'))): return True
        return False
    lines = sorted(set(open(file, encoding='utf-8', errors='replace').read().split('\n')) - {''})
    bad = [l for l in lines if not known(l)]
    for l in bad: print('   no translation:', repr(l))
    print('sentences of the program: %d came up, %d without a translation' % (len(lines), len(bad)))
    return len(bad)

if __name__ == '__main__':
    a = sys.argv[1:] or ['check']
    if a[0] == 'keys':
        for i, k in enumerate(keys(), 1): print('%d\t%s' % (i, k.replace('\n', '\\n')))
    elif a[0] == 'new': json.dump({k: '' for k in keys()}, open(ROOT + '/romfs/lang/%s.json' % a[1], 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    elif a[0] == 'merge':
        ks = list(keys()); f = ROOT + '/romfs/lang/%s.json' % a[1]
        d = json.load(open(f, encoding='utf-8')) if os.path.exists(f) else {}
        for l in open(a[2], encoding='utf-8').read().split('\n'):
            if '\t' in l: n, v = l.split('\t', 1); d[ks[int(n) - 1]] = v.replace('\\n', '\n')
        json.dump({k: d[k] for k in ks if k in d}, open(f, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    elif a[0] == 'seen': sys.exit(bool(seen(a[1])))
    else: sys.exit(bool(check()))
