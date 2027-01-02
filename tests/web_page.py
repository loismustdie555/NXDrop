# The page itself in a real browser. web_page.py SERVER PICTURES [firefox]
import subprocess, sys, tempfile, os, random, time, re, zipfile, shutil
from playwright.sync_api import sync_playwright
exe = os.path.abspath(sys.argv[1]); out = os.path.abspath(sys.argv[2]); os.makedirs(out, exist_ok=True)
checks = bad = 0
def want(ok, what):
    global checks, bad
    checks += 1
    if not ok: bad += 1; print('  WRONG', what, '(line %d)' % sys._getframe(1).f_lineno)
d = tempfile.mkdtemp(); port = random.randint(20000, 50000)
for f in ('Nintendo/Contents', 'Nintendo/Album/2026', 'atmosphere', 'switch', 'Music/Live', 'Pictures'): os.makedirs(d + '/' + f)
for n, s in (('hbmenu.nro', 700000), ('notes.txt', 900), ('A very long file name that goes on and on, and then on some more until nobody reads it any longer.zip', 5300000)): open(d + '/' + n, 'wb').write(os.urandom(s))
src = tempfile.mkdtemp(); os.makedirs(src + '/Folder/In it/deeper')
for n, s in (('small.txt', 20), ('notes.txt', 50), ('big.bin', 9000000), ('Folder/one.txt', 10), ('Folder/In it/two.txt', 10), ('Folder/In it/deeper/drei ß.txt', 10)): open(src + '/' + n, 'wb').write(os.urandom(s))
p = subprocess.Popen([exe, d, str(port)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, cwd=os.path.dirname(os.path.dirname(exe)))
def tell(c): p.stdin.write(c + '\n'); p.stdin.flush(); return p.stdout.readline().strip()
def view(): return tell('view').split(' ')
while view()[0] != '2': time.sleep(.05)
errors = []
with sync_playwright() as pw:
    fox = len(sys.argv) > 3 and sys.argv[3] == 'firefox'
    br = pw.firefox.launch() if fox else pw.chromium.launch(executable_path=next((x for x in ('/usr/bin/google-chrome',) if os.path.exists(x)), None))
    def page(**k):
        c = br.new_context(accept_downloads=True, **k); g = c.new_page(); g.set_default_timeout(6000)
        g.on('pageerror', lambda e: errors.append(str(e))); g.on('console', lambda m: errors.append(m.text) if m.type == 'error' and '404' not in m.text and 'REFUSED' not in m.text and '401' not in m.text and '409' not in m.text and '403' not in m.text and '400' not in m.text else None); return g
    shot = lambda g, n: g.screenshot(path=out + '/' + n + '.png')
    g = page(viewport={'width': 1180, 'height': 760}); g.goto('http://127.0.0.1:%d/' % port)
    g.wait_for_selector('#door strong'); want(g.inner_text('#door strong') == view()[4], 'the same number'); shot(g, '1-asks')
    tell('once'); g.wait_for_selector('.row'); g.wait_for_timeout(1500); want(g.inner_text('#name') == "Jonas's Switch", 'name'); shot(g, '2-files')
    names = lambda: g.eval_on_selector_all('.row .n span', 'e=>e.map(x=>x.textContent)')
    want(names()[:3] == ['atmosphere', 'Music', 'Nintendo'] and 'notes.txt' in names(), names())
    g.click('text=Music'); g.wait_for_selector('text=Live'); g.click('#crumbs button:first-child'); g.wait_for_selector('text=notes.txt')
    g.set_input_files('#pick', [src + '/small.txt', src + '/notes.txt', src + '/big.bin']); g.wait_for_selector('dialog[open]'); shot(g, '3-there-already'); g.click('text=Keep Both')
    g.wait_for_selector('text=All files copied'); g.wait_for_selector('text=big.bin'); shot(g, '4-copied')
    want(open(d + '/big.bin', 'rb').read() == open(src + '/big.bin', 'rb').read() and open(d + '/notes (2).txt', 'rb').read() == open(src + '/notes.txt', 'rb').read() and os.path.getsize(d + '/notes.txt') == 900, 'uploaded, both kept')
    g.click('#moves h3 button'); g.set_input_files('#pick', [src + '/notes.txt']); g.wait_for_selector('dialog[open]'); g.click('dialog >> text=Replace'); g.wait_for_selector('text=All files copied'); want(os.path.getsize(d + '/notes.txt') == 50, 'replaced')
    g.click('.row:has-text("notes (2).txt") .m'); shot(g, '5-menu'); g.click('dialog >> text=Rename'); g.fill('dialog input', 'bad:name'); g.press('dialog input', 'Enter'); g.wait_for_selector('text=can\'t be used'); g.click('dialog >> text=OK')
    g.click('.row:has-text("notes (2).txt") .m'); g.click('dialog >> text=Rename'); g.fill('dialog input', 'renamed é.txt'); g.press('dialog input', 'Enter'); g.wait_for_selector('.row:has-text("renamed é.txt")'); want(os.path.exists(d + '/renamed é.txt'), 'renamed')
    g.click('text=New Folder'); g.fill('dialog input', 'Made here'); g.click('dialog >> text=OK'); g.wait_for_selector('.row:has-text("Made here")'); want(os.path.isdir(d + '/Made here'), 'folder')
    for n in ('small.txt', 'renamed é.txt'): g.check('.row:has-text("%s") input' % n)
    shot(g, '6-selected')
    with g.expect_download() as dl: g.click('#tools >> text=Download')
    zf = zipfile.ZipFile(dl.value.path()); want(dl.value.suggested_filename == 'SD Card, 2 items.zip' and sorted(zf.namelist()) == ['renamed é.txt', 'small.txt'] and zf.read('small.txt') == open(src + '/small.txt', 'rb').read(), 'two files as a ZIP'); g.wait_for_timeout(500)
    with g.expect_download() as dl: g.click('.row:has-text("small.txt") .m'); g.click('dialog >> text=Download')
    want(dl.value.suggested_filename == 'small.txt' and open(dl.value.path(), 'rb').read() == open(src + '/small.txt', 'rb').read(), 'one file as it is')
    with g.expect_download() as dl: g.click('.row:has-text("Music") .m'); shot(g, '5b-folder-menu'); g.click('dialog >> text=Download as ZIP')
    want(dl.value.suggested_filename == 'Music.zip' and 'Music/Live/' in zipfile.ZipFile(dl.value.path()).namelist(), 'a folder')
    g.wait_for_timeout(300); g.check('.row:has-text("Music") input'); g.click('#tools >> text=Select All'); want(g.locator('.row.sel').count() == g.locator('.row').count() and not g.locator('#tools >> text=Select All').count(), 'everything'); shot(g, '6b-all'); g.click('#tools >> text=Cancel')
    # deleting a folder: not by Enter, not by one click
    os.makedirs(d + '/Photos/Trip'); [open(d + '/Photos/Trip/%d.jpg' % i, 'wb').write(b'x' * 999999) for i in range(12)]; g.reload(); g.wait_for_selector('.row:has-text("Photos")')
    g.click('.row:has-text("Photos") .m'); g.click('dialog >> text=Delete'); g.wait_for_selector('dialog input'); shot(g, '7b-delete-folder'); want('12 files, 1 folder' in g.inner_text('dialog p >> nth=0'), g.inner_text('dialog p >> nth=0'))
    dele = g.locator('dialog .foot button').nth(1); want(dele.is_disabled(), 'Delete is locked'); g.press('dialog input', 'Enter'); g.wait_for_timeout(300); want(os.path.isdir(d + '/Photos') and g.locator('dialog[open]').count() == 1, 'Enter does nothing')
    g.fill('dialog input', 'delet'); want(dele.is_disabled(), 'not with half the word'); g.fill('dialog input', 'DELETE'); want(dele.is_enabled(), 'open'); g.press('dialog input', 'Escape'); g.wait_for_timeout(300); want(os.path.isdir(d + '/Photos'), 'Escape')
    g.click('.row:has-text("Photos") .m'); g.click('dialog >> text=Delete'); g.fill('dialog input', 'delete'); g.locator('dialog .foot button').nth(1).click(); g.wait_for_selector('.row:has-text("Photos")', state='detached'); want(not os.path.exists(d + '/Photos'), 'deleted when meant')
    g.click('.row:has-text("small.txt") .m'); g.click('dialog >> text=Delete'); g.wait_for_selector('dialog .bad'); want(g.evaluate('document.activeElement.textContent') == 'Cancel', 'Cancel has the focus'); g.keyboard.press('Enter'); g.wait_for_timeout(300); want(os.path.exists(d + '/small.txt'), 'Enter means Cancel')
    for n in ('small.txt', 'renamed é.txt'): g.check('.row:has-text("%s") input' % n)
    g.click('#tools >> text=Delete'); g.click('dialog >> text=Delete >> nth=-1'); g.wait_for_selector('.row:has-text("small.txt")', state='detached'); want(not os.path.exists(d + '/small.txt'), 'deleted')
    g.click('.row:has-text("Nintendo") .m'); g.click('dialog >> text=Delete'); g.wait_for_selector('text=can\'t be deleted'); shot(g, '7-protected'); g.click('dialog >> text=OK'); want(os.path.isdir(d + '/Nintendo'), 'protected')
    # a folder dropped from the PC: made up, because a test can't drag
    g.evaluate('''async()=>{const F=(n,t)=>({isFile:true,name:n,file:a=>a(new File([t],n))}),D=(n,k)=>({isFile:false,name:n,createReader(){let x=[k,[]];return{readEntries:a=>a(x.shift())}}});
        const o=[];await walk(D("Folder",[F("one.txt","1"),D("In it",[F("two.txt","22")])]),"",o);await send(o)}''')
    g.wait_for_selector('.row:has-text("Folder") >> nth=0'); g.wait_for_timeout(800); want(open(d + '/Folder/In it/two.txt').read() == '22', 'a whole folder')
    g.click('nav >> text=Install Games'); g.wait_for_selector('text=Drop games here'); g.set_input_files('#pick', [d + '/game.nsp']); g.wait_for_selector('#waits:has-text("asks whether to install")'); shot(g, '8-install'); want(tell('install') == '1 0', 'installed')
    g.set_input_files('#pick', [src + '/big.bin']); g.wait_for_selector('text=left out'); g.click('dialog >> text=OK')
    g.click('nav >> text=Game Saves'); g.wait_for_selector('text=Hazelfield'); shot(g, '9-saves')
    with g.expect_download() as dl: g.click('.row:has-text("Hazelfield") .m'); g.click('dialog >> text=Download')
    want(dl.value.suggested_filename.startswith('Hazelfield, Jonas ['), dl.value.suggested_filename); dl.value.save_as(src + '/s.zip'); g.set_input_files('#pick', [src + '/s.zip']); g.wait_for_selector('#waits:has-text("asks who gets the save")'); want(tell('saves') == 'same', 'saves'); tell('nosave')
    # back and forward
    os.makedirs(d + '/Walk/one & 100% #1/ガラス?'.replace('?', '')); [open(d + '/Walk/f%03d.txt' % i, 'w').close() for i in range(80)]; b_ = page(viewport={'width': 1000, 'height': 600}); b_.goto('http://127.0.0.1:%d/#k=%s' % (port, view()[2])); b_.wait_for_selector('.row:has-text("Walk")')
    at = lambda: b_.inner_text('#crumbs').replace('\n', ' ').strip()
    def here(s, what): 
        try: b_.wait_for_function('s=>document.querySelector("#crumbs")?.textContent.replace(/›/g,"/")===s', arg=s); b_.wait_for_timeout(150); want(True, '')
        except Exception: want(False, '%s: %s, not %s' % (what, at(), s))
    want('k=' not in b_.url, 'no code in the address'); b_.click('.row:has-text("Walk") .n'); here('SD Card/Walk', 'in'); b_.evaluate('document.querySelector("#list").scrollTop=1500'); b_.evaluate('document.querySelector("#list").scrollTop=0'); b_.click('.row:has-text("one & 100") .n'); here('SD Card/Walk/one & 100% #1', 'deeper'); b_.click('.row .n'); here('SD Card/Walk/one & 100% #1/ガラス', 'deepest')
    want('ガラス' in b_.title(), b_.title())
    b_.go_back(); here('SD Card/Walk/one & 100% #1', 'back'); want(b_.locator('.row:has-text("ガラス")').count() == 1, 'its list'); b_.go_back(); here('SD Card/Walk', 'back'); b_.go_forward(); here('SD Card/Walk/one & 100% #1', 'forward'); b_.go_forward(); here('SD Card/Walk/one & 100% #1/ガラス', 'forward')
    b_.reload(); here('SD Card/Walk/one & 100% #1/ガラス', 'reloaded'); b_.go_back(); here('SD Card/Walk/one & 100% #1', 'back after reloading'); b_.go_back(); here('SD Card/Walk', 'and once more')
    b_.evaluate('document.querySelector("#list").scrollTop=900'); b_.click('nav >> text=Game Saves'); here('Game Saves', 'another drive'); b_.click('nav >> text=Install Games'); here('Install Games', 'the third'); b_.go_back(); here('Game Saves', 'back over drives'); b_.go_back(); here('SD Card/Walk', 'to the card'); want(abs(b_.evaluate('document.querySelector("#list").scrollTop') - 900) < 60, 'at the same place in the list: %s' % b_.evaluate('document.querySelector("#list").scrollTop'))
    b_.click('#crumbs button:first-child'); here('SD Card', 'by the path'); b_.go_back(); here('SD Card/Walk', 'back from the path'); b_.go_back(); here('SD Card', 'the beginning'); b_.go_forward(); here('SD Card/Walk', 'in again')
    # the button while a question is open closes only the question
    b_.click('.row:has-text("f000") .m'); b_.go_back(); b_.wait_for_timeout(400); want(not b_.locator('dialog[open]').count(), 'closed'); here('SD Card/Walk', 'still here'); b_.click('.row:has-text("one & 100") .m'); b_.click('dialog >> text=Delete'); b_.wait_for_selector('dialog .bad'); b_.go_back(); b_.wait_for_timeout(400); want(os.path.isdir(d + '/Walk/one & 100% #1') and not b_.locator('dialog[open]').count(), 'nothing deleted'); b_.go_back(); here('SD Card', 'and then back')
    # a folder that is gone by now, and addresses that make no sense
    b_.go_forward(); here('SD Card/Walk', 'forward'); b_.click('.row:has-text("one & 100") .n'); here('SD Card/Walk/one & 100% #1', 'in'); b_.click('#crumbs button:first-child'); here('SD Card', 'top'); shutil.rmtree(d + '/Walk/one & 100% #1'); b_.go_back(); here('SD Card/Walk', 'gone: the folder above'); want(b_.url.endswith('#card/Walk'), b_.url)
    b_.go_back(); here('SD Card/Walk', 'back'); b_.go_back(); here('SD Card', 'start')
    for h in ('#card/%E0%A4%A', '#nothing/x', '#card/../..', '#card//', '#saves/x', '#<img src=x onerror=alert(1)>', '#card/%3Cimg src=x onerror=alert(1)%3E', '#card/%00'):
        b_.evaluate('h=>{location.hash=h}', h); b_.wait_for_timeout(250); want(at().startswith(('SD Card', 'Game Saves')) and b_.locator('#crumbs img').count() == 0 and b_.locator('.row').count() > 0, 'address %s: %s' % (h, at()))
    b_.go_back(); b_.wait_for_timeout(300); want(b_.locator('.row').count() > 0, 'still works')
    for i in range(6): b_.evaluate('history.%s()' % random.choice(('back', 'forward')))
    b_.wait_for_timeout(700); want(b_.evaluate('location.hash===address(drive,dir)'), 'many at once: address and list agree')
    b_.close()
    # a USB drive: it comes and goes by itself
    u = tempfile.mkdtemp(); os.makedirs(u + '/Movies'); open(u + '/theirs.txt', 'w').write('x')
    b_ = page(viewport={'width': 1180, 'height': 760}); b_.goto('http://127.0.0.1:%d/#k=%s' % (port, view()[2])); b_.wait_for_selector('.row:has-text("notes.txt")'); want(b_.locator('nav button').count() == 3, 'no drive yet')
    tell('plug ' + u); b_.wait_for_selector('nav >> text=SanDisk Ultra'); want(b_.locator('.row:has-text("notes.txt")').count() == 1, 'still on the SD card')
    b_.click('nav >> text=SanDisk Ultra'); here('SanDisk Ultra', 'the drive'); b_.click('.row:has-text("Movies") .n'); here('SanDisk Ultra/Movies', 'in'); want(b_.url.endswith('#usb1/Movies'), b_.url)
    b_.set_input_files('#pick', [src + '/big.bin']); b_.wait_for_selector('.row:has-text("big.bin")'); want(open(u + '/Movies/big.bin', 'rb').read() == open(src + '/big.bin', 'rb').read(), 'uploaded to the drive')
    b_.set_input_files('#pick', []); b_.set_input_files('#pick', [src + '/big.bin']); b_.wait_for_selector('dialog[open]'); b_.click('text=Keep Both'); b_.wait_for_selector('.row:has-text("big (2).bin")')
    b_.click('.row:has-text("big (2).bin") .m'); b_.click('dialog >> text=Delete'); b_.click('dialog >> text=Delete >> nth=-1'); b_.wait_for_selector('.row:has-text("big (2).bin")', state='detached'); want(os.listdir(u + '/Movies') == ['big.bin'], 'deleted on the drive')
    b_.click('#crumbs button:first-child'); here('SanDisk Ultra', 'top'); shot(b_, 'd-usb-drive')
    with b_.expect_download() as dl: b_.click('.row:has-text("Movies") .m'); b_.click('dialog >> text=Download as ZIP')
    want(dl.value.suggested_filename == 'Movies.zip', dl.value.suggested_filename); want('free' in b_.inner_text('nav small') and 'SD' not in b_.inner_text('nav small'), b_.inner_text('nav small'))
    b_.reload(); here('SanDisk Ultra', 'reloaded'); tell('unplug'); here('SD Card', 'pulled out: back to the SD card'); want(b_.locator('nav button').count() == 3, 'the drive is gone from the side')
    b_.evaluate('location.hash="#usb1/Movies"'); b_.wait_for_timeout(600); want(b_.locator('.none').count() == 1 or at() .startswith('SD Card'), 'an old address of a drive: ' + at()); b_.close()
    # every language: the page speaks it, fits, and deletes only after its own word
    import json
    words = lambda c: json.load(open(os.path.dirname(os.path.abspath(__file__)) + '/../romfs/lang/%s.json' % c, encoding='utf-8')) if c != 'en' else {}
    for c in ('de', 'es', 'fr', 'it', 'nl', 'pt', 'pt-BR', 'ru', 'ja', 'ko', 'zh-Hans', 'zh-Hant', 'en'):
        want(tell('lang ' + c) == c, c); W_ = words(c); t_ = lambda k: W_.get(k, k)
        os.makedirs(d + '/Box/in it'); open(d + '/Box/a.txt', 'w').close(); open(d + '/Box/b.txt', 'w').close()
        h = page(viewport={'width': 1180, 'height': 760}); h.goto('http://127.0.0.1:%d/#k=%s' % (port, view()[2])); h.wait_for_selector('.row:has-text("Box")')
        want(h.evaluate('document.documentElement.lang') == c and h.inner_text('nav button >> nth=2').strip() == t_('Game Saves') and t_('Upload') in h.inner_text('#tools'), c + ' speaks: ' + h.inner_text('#tools'))
        h.click('.row:has-text("Box") .m'); want(t_('Download as ZIP') in h.inner_text('dialog'), c + ' menu'); h.click('dialog .menu button:last-child'); h.wait_for_selector('dialog input'); x = h.inner_text('dialog'); two = t_('{} file|{} files').split('|'); two = two[min(1, len(two) - 1)].replace('{}', '2')
        want(two in x and '{' not in x and '|' not in x and 'undefined' not in x, c + ' question: ' + x); b2 = h.locator('dialog .foot button').nth(1); want(b2.is_disabled(), c + ' locked')
        if c in ('de', 'ja'): shot(h, 'l-' + c)
        h.fill('dialog input', t_('DELETE')[:-1]); want(b2.is_disabled(), c + ' half the word'); h.fill('dialog input', t_('DELETE').lower()); want(b2.is_enabled(), c + ' the word'); b2.click(); h.wait_for_selector('.row:has-text("Box")', state='detached'); want(not os.path.exists(d + '/Box'), c + ' deleted')
        for i in (1, 2): h.click('nav button >> nth=%d' % i); h.wait_for_timeout(150); y = h.inner_text('main'); want('{' not in y and '|' not in y and 'undefined' not in y, c + ' page ' + y[:200])
        if c != 'en':
            left = [k for k in ('Select', 'Download', 'Delete', 'Choose', 'Cancel', 'Drop games', 'free on') if k in h.inner_text('body') and not any(k in v for v in W_.values())]; want(not left, c + ' left in English: %s' % left)
        h.close(); m_ = page(**{k: v for k, v in pw.devices['iPhone SE'].items() if not (fox and k == 'is_mobile')}); m_.goto('http://127.0.0.1:%d/#k=%s' % (port, view()[2])); m_.wait_for_selector('.row'); m_.check('.row:has-text("notes.txt") input'); m_.wait_for_timeout(100)
        want(m_.evaluate('document.documentElement.scrollWidth-innerWidth') <= 0, c + ' fits a small phone'); out_ = m_.evaluate('[...document.querySelectorAll("#tools button,nav button span")].filter(e=>e.getBoundingClientRect().right>innerWidth+1||e.getBoundingClientRect().left<-1).map(e=>e.textContent)'); want(not out_, c + ' buttons outside: %s' % out_)
        if c == 'ru': shot(m_, 'l-ru-phone')
        m_.close()
    # the console changes its language: an open page follows by itself
    h = page(viewport={'width': 1180, 'height': 760}); h.goto('http://127.0.0.1:%d/#k=%s' % (port, view()[2])); h.wait_for_selector('.row'); tell('lang fr'); h.wait_for_selector('html[lang=fr]', timeout=9000, state='attached'); h.wait_for_selector('.row'); want('Envoyer' in h.inner_text('#tools'), 'follows'); tell('lang en'); h.close()
    # a phone that has scanned the code, in the dark
    f = page(**{**{k: v for k, v in pw.devices['iPhone 13'].items() if not (fox and k == 'is_mobile')}, 'color_scheme': 'dark'}); f.goto('http://127.0.0.1:%d/#k=%s' % (port, view()[2])); f.wait_for_selector('.row'); want('k=' not in f.url, 'the code is gone from the address'); f.wait_for_timeout(1500); shot(f, 'a-phone')
    w = f.evaluate('document.documentElement.scrollWidth-innerWidth'); want(w <= 0, 'fits a phone: %d' % w)
    f.click('.row:has-text("notes.txt") .m'); shot(f, 'b-phone-menu'); f.click('dialog >> text=Cancel')
    f.check('.row:has-text("Music") input'); shot(f, 'b2-phone-selected'); w = f.evaluate('document.documentElement.scrollWidth-innerWidth'); want(w <= 0, 'fits with a selection: %d' % w); f.click('#tools >> text=Cancel')
    g.close(); tell('stop'); f.wait_for_selector('text=can\'t be reached', timeout=15000); shot(f, 'c-gone'); tell('start'); f.wait_for_selector('#door strong', timeout=15000); want(True, 'asks again by itself')
    n = page(); n.goto('http://127.0.0.1:%d/' % port); n.wait_for_timeout(7500); n.reload(); 
    tell('no'); tell('no'); br.close()
want(not errors, errors[:3]); p.stdin.write('quit\n'); p.stdin.flush(); want(p.stdout.readline().strip().startswith('bye'), 'closes')
print('page: %d checks, %d wrong' % (checks, bad)); sys.exit(bool(bad))
