#!/bin/bash
# The four scripts of East Asia as single fonts for the pictures, in place of the console's own (apt install fonts-noto-cjk, pip install fonttools).
mkdir -p build/fonts; [ -f build/fonts/kr.otf ] && exit 0
T=/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc; [ -f $T ] || { echo "no fonts for East Asia: apt install fonts-noto-cjk"; exit 0; }
python3 - "$T" <<'P'
import sys
from fontTools.ttLib import TTCollection
for f in TTCollection(sys.argv[1]).fonts:
    n = f['name'].getDebugName(1)
    for end, out in (('CJK JP', 'jp'), ('CJK SC', 'sc'), ('CJK TC', 'tc'), ('CJK KR', 'kr')):
        if n.endswith(end): f.save('build/fonts/%s.otf' % out)
P
