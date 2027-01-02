# Files over Wi-Fi: the real server with everything a friendly and an unfriendly browser may send. web_test.py SERVER
import subprocess, sys, tempfile, os, socket, json, random, threading, time, http.client, re, zipfile, io, shutil
from urllib.parse import quote
exe = os.path.abspath(sys.argv[1]); only_raw = len(sys.argv) > 2
checks = bad = 0
def want(ok, what):
    global checks, bad
    checks += 1
    if not ok: bad += 1; print('  WRONG', what, '(line %d)' % sys._getframe(1).f_lineno)
d = tempfile.mkdtemp(); port = random.randint(20000, 50000)
for f in ('Nintendo/Contents', 'Nintendo/Album/2026', 'atmosphere', 'switch', 'stuff/deep/er'): os.makedirs(d + '/' + f)
open(d + '/Nintendo/Contents/keep.nca', 'wb').write(b'k' * 99); open(d + '/Nintendo/Album/2026/shot.jpg', 'wb').write(b'\xff\xd8jpeg'); open(d + '/stuff/a.txt', 'w').write('hello')
p = subprocess.Popen([exe, d, str(port)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, cwd=os.path.dirname(os.path.dirname(exe)))
lock = threading.Lock()
def tell(c):
    with lock: p.stdin.write(c + '\n'); p.stdin.flush(); return p.stdout.readline().strip()
def view(): v = tell('view').split(' '); return dict(state=int(v[0]), url=v[1], code=v[2], ask=int(v[3]), number=int(v[4]), devices=int(v[5]), known=int(v[6]))
for _ in range(100):
    if view()['state'] == 2: break
    time.sleep(.05)
class Dev:
    def __init__(s, agent='Mozilla/5.0 (Windows NT 10.0)'): s.cookie = None; s.agent = agent; s.c = None
    def call(s, method, path, body=None, headers=None, keep=True, host=None):
        h = {'User-Agent': s.agent, 'Host': host or '127.0.0.1:%d' % port}
        if s.cookie: h['Cookie'] = s.cookie
        if method != 'GET': h['X-NXDrop'] = '1'
        h.update(headers or {}); h = {k: v for k, v in h.items() if v is not None}
        for t in range(2):
            if not s.c: s.c = http.client.HTTPConnection('127.0.0.1', port, timeout=20)
            try: s.c.request(method, path, body, h); r = s.c.getresponse(); data = r.read(); break
            except (http.client.RemoteDisconnected, BrokenPipeError, ConnectionResetError):
                s.c.close(); s.c = None
                if t: raise
        if r.getheader('Set-Cookie'): s.cookie = r.getheader('Set-Cookie').split(';')[0]; s.flags = r.getheader('Set-Cookie')
        if r.will_close: s.c.close(); s.c = None
        s.h = r.headers
        return r.status, data
    def j(s, *a, **k): c, b = s.call(*a, **k); return c, json.loads(b)
def path(q, **k): return '/api/' + q + '?' + '&'.join(a + '=' + quote(str(v), safe='') for a, v in k.items())
E_ = lambda: None

print('getting in')
a = Dev()
want(a.call('GET', '/')[0] == 200 and b'NXDrop' in a.call('GET', '/')[1], 'page')
want("default-src 'none'" in a.h['Content-Security-Policy'] and a.h['X-Frame-Options'] == 'DENY', 'headers')
want(a.call('GET', '/icon.png')[1][:4] == b'\x89PNG' and a.call('GET', '/etc/passwd')[0] == 404 and a.call('GET', '/../web.hpp')[0] == 404, 'only its own files')
want(a.call('GET', path('list', d=0, p='/'))[0] == 401 and a.call('PUT', path('file', d=0, p='/x'), b'1')[0] == 401 and not os.path.exists(d + '/x'), 'locked')
c, r = a.j('POST', '/api/enter'); want('ask' in r and view()['number'] == r['ask'], 'asks with the same number')
want('HttpOnly' in a.flags and 'SameSite=Strict' in a.flags, 'cookie')
b = Dev('iPhone'); want(b.j('POST', '/api/enter')[1] == {'wait': True}, 'one question at a time')
want(a.call('GET', path('list', d=0, p='/'))[0] == 401, 'still locked'); tell('once')
want(a.j('POST', '/api/enter')[1] == {'in': True} and a.call('GET', path('list', d=0, p='/'))[0] == 200, 'in after the yes')
time.sleep(1.1); want('ask' in b.j('POST', '/api/enter')[1], 'the next one'); tell('no'); want(b.j('POST', '/api/enter')[1] == {'no': True}, 'no')
for i in range(3):
    time.sleep(1.1); r = b.j('POST', '/api/enter?again=1')
    if 'ask' in r[1]: tell('no')
want(b.j('POST', '/api/enter?again=1') == (403, {'no': True}) and view()['ask'] == 0, 'after three times no it is quiet')
q = Dev('Android Mobile'); want(q.j('POST', '/api/enter?k=' + 'ab' * 10)[1] != {'in': True}, 'a wrong code')
q = Dev('Android Mobile'); want(q.j('POST', '/api/enter?k=' + view()['code'])[1] == {'in': True}, 'the right code')
want(Dev().j('POST', '/api/enter?k=')[1] != {'in': True}, 'an empty code')
g = Dev(); g.cookie = 'nxdrop=' + 'f' * 32; want(g.call('GET', '/api/state')[0] == 401, 'an invented cookie')
g.cookie = 'nxdrop=x; nxdrop='; want(g.call('GET', '/api/state')[0] == 401, 'a broken cookie')

print('pages from elsewhere')
want(a.call('GET', '/api/state', host='evil.example')[0] == 403, 'a foreign name'); want(a.call('GET', '/api/state', host='evil.example:%d' % port)[0] == 403, 'a foreign name with the port')
want(a.call('POST', path('delete', d=0, p='/stuff'), headers={'Origin': 'http://evil.example'})[0] == 403, 'a foreign page')
want(a.call('POST', path('delete', d=0, p='/stuff'), headers={'X-NXDrop': None})[0] == 403 and os.path.exists(d + '/stuff'), 'without our mark')
want(a.call('GET', path('delete', d=0, p='/stuff'))[0] == 404 and os.path.exists(d + '/stuff'), 'as a link')

print('files')
def put(dev, drive, name, data, **k): return dev.j('PUT', path('file', d=drive, p=name, **k), data)
for n in (0, 1, 1023, 65536, 1048576, 1048577, 4194304, 4194305, 9000001):
    x = os.urandom(n); want(put(a, 0, '/stuff/f%d' % n, x)[0] == 200 and open(d + '/stuff/f%d' % n, 'rb').read() == x, n)
    want(a.call('GET', path('file', d=0, p='/stuff/f%d' % n)) == (200, x), 'back %d' % n)
x = os.urandom(3000000)
for name in ('Patinée ガラス 😀.txt', "a & b + c = d %41 #1;'.txt", 'x' * 180):
    want(put(a, 0, '/' + name, x[:99])[0] == 200 and open(d + '/' + name, 'rb').read() == x[:99], name); a.call('GET', path('file', d=0, p='/' + name)); want(quote(name, safe='-_.~') in a.h['Content-Disposition'], 'name in the header')
want(any(i['n'] == 'Patinée ガラス 😀.txt' for i in a.j('GET', path('list', d=0, p='/'))[1]), 'list')
want(put(a, 0, '/stuff/a.txt', b'new')[0] == 409 and open(d + '/stuff/a.txt').read() == 'hello', 'not over an existing file')
want(put(a, 0, '/stuff/a.txt', b'new', over=1)[0] == 200 and open(d + '/stuff/a.txt').read() == 'new', 'over it if asked')
for h, w in (('bytes=0-9', x[:10]), ('bytes=100-', x[100:]), ('bytes=-7', x[-7:]), ('bytes=5-99999999', x[5:])):
    put(a, 0, '/r', x, over=1); want(a.call('GET', path('file', d=0, p='/r'), headers={'Range': h}) == (206, w), h)
for h in ('bytes=9999999-', 'bytes=5-2'): want(a.call('GET', path('file', d=0, p='/r'), headers={'Range': h})[0] == 416, h)
for h in ('bytes=x', 'bytes=1-2,4-5', 'lines=1-2'): want(a.call('GET', path('file', d=0, p='/r'), headers={'Range': h})[0] == 200, h)
a.call('GET', path('file', d=0, p='/Nintendo/Album/2026/shot.jpg', view=1)); want(a.h['Content-Type'] == 'image/jpeg' and 'sandbox' in a.h['Content-Security-Policy'], 'a picture to look at')
put(a, 0, '/evil.html', b'<script>'); a.call('GET', path('file', d=0, p='/evil.html', view=1)); want(a.h['Content-Type'] == 'application/octet-stream' and 'attachment' in a.h['Content-Disposition'], 'a page on the card is never shown')
want(a.call('POST', path('folder', d=0, p='/new'))[0] == 200 and a.call('POST', path('folder', d=0, p='/new'))[0] == 409 and a.call('POST', path('folder', d=0, p='/new', there=1))[0] == 200, 'folders')
want(a.call('POST', path('rename', d=0, p='/new', to='/newer'))[0] == 200 and os.path.isdir(d + '/newer') and a.call('POST', path('rename', d=0, p='/newer', to='/a:b'))[0] == 400, 'rename')
want(a.call('POST', path('delete', d=0, p='/newer'))[0] == 200 and not os.path.exists(d + '/newer') and a.call('POST', path('delete', d=0, p='/newer'))[0] == 404, 'delete')

print('what must not work')
open(os.path.dirname(d) + '/nxd-outside', 'w').write('secret')
for x_ in ('/../nxd-outside', '/stuff/../../nxd-outside', '..', '', 'stuff', '//', '/stuff/', '/./stuff', '/a\\..\\b', '/C:/x', '/a\x01b', '/' + 'y' * 900, 'sdmc:/x'):
    for m, c_ in (('GET', 'list'), ('GET', 'file'), ('PUT', 'file'), ('POST', 'delete'), ('POST', 'folder'), ('POST', 'rename')):
        s, r = a.call(m, path(c_, d=0, p=x_, to='/zz'), b'123' if m == 'PUT' else None); want(s >= 400 and b'secret' not in r, (m, c_, x_))
want(open(os.path.dirname(d) + '/nxd-outside').read() == 'secret', 'outside untouched')
for x_ in ('/Nintendo', '/Nintendo/Contents', '/Nintendo/Contents/keep.nca', '/atmosphere', '/switch', '/NINTENDO', '/'):
    want(a.call('POST', path('delete', d=0, p=x_))[0] in (400, 403), 'delete ' + x_)
want(put(a, 0, '/Nintendo/Contents/keep.nca', b'x', over=1)[0] == 403 and put(a, 0, '/stuff', b'x', over=1)[0] == 409 and open(d + '/Nintendo/Contents/keep.nca').read() == 'k' * 99, 'protected')
for dr in '3456': want(a.call('GET', '/api/list?d=%s&p=/' % dr)[0] == 404, 'no USB drive ' + dr)
for dr in ('', '7', '9', '-1', '00', 'x'): want(a.call('GET', '/api/list?d=%s&p=/' % dr)[0] == 400, 'drive ' + dr)

print('installing and saves')
nsp = open(d + '/game.nsp', 'rb').read()
want(put(a, 1, '/My Game.nsp', nsp)[0] == 200 and tell('asks').startswith('My Game.nsp'), 'the console asks'); want('asks whether to install' in a.j('GET', '/api/state')[1]['waits'], 'and the page says so')
want(tell('install') == '1 0', 'installed')
s, r = put(a, 1, '/broken.nsp', nsp[:200] + os.urandom(3000)); want(s == 400 and r['error'] and tell('asks').startswith('-'), 'a broken one'); want(put(a, 1, '/a.txt', b'1')[0] == 400, 'no title')
saves = a.j('GET', path('list', d=2, p='/'))[1]; want(len(saves) == 2, 'saves')
z = a.call('GET', path('file', d=2, p='/' + saves[0]['n']))[1]; want(zipfile.ZipFile(io.BytesIO(z)).testzip() is None and len(z) == saves[0]['s'], 'a save as ZIP')
want(put(a, 2, '/back.zip', z)[0] == 200 and tell('asks').endswith('|Hazelfield') or tell('asks').endswith('|Island Days'), 'a save comes back: the console asks'); want(tell('saves') == 'same', 'nothing changed yet'); tell('nosave')
want(a.call('POST', path('delete', d=2, p='/' + saves[0]['n']))[0] == 200 and tell('saves') == 'same', 'deleting there never deletes a save')
want(put(a, 2, '/b.zip', z[:500])[0] >= 400 and put(a, 2, '/b.zip', os.urandom(5000))[0] >= 400, 'no save')

print('bad manners')
def raw(data, close=False, read=True, wait=5):
    s = socket.create_connection(('127.0.0.1', port), timeout=wait)
    try:
        s.sendall(data)
        if close: s.shutdown(socket.SHUT_WR)
        out = b''
        while read:
            k = s.recv(65536)
            if not k: break
            out += k
        return out
    except OSError: return b'-'
    finally: s.close()
H = b'Host: 127.0.0.1\r\n'; C = b'Cookie: ' + a.cookie.encode() + b'\r\nX-NXDrop: 1\r\n'
for x_ in (b'\r\n\r\n', b'GET\r\n\r\n', b'GET / HTTP/1.1\r\n\r\n', b'\x16\x03\x01\x02\x00\x01' * 99, b'GET /%zz HTTP/1.1\r\n' + H + b'\r\n', b'GET /%00 HTTP/1.1\r\n' + H + b'\r\n', b'A' * 40000,
           b'PUT /api/file?d=0&p=/t1 HTTP/1.1\r\n' + H + C + b'Transfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n', b'PUT /api/file?d=0&p=/t2 HTTP/1.1\r\n' + H + C + b'\r\nhello',
           b'PUT /api/file?d=0&p=/t3 HTTP/1.1\r\n' + H + C + b'Content-Length: -5\r\n\r\nhello', b'PUT /api/file?d=0&p=/t4 HTTP/1.1\r\n' + H + C + b'Content-Length: 99999999999999999999\r\n\r\nhello',
           b'PUT /api/file?d=0&p=/t5 HTTP/1.1\r\n' + H + C + b'Content-Length: 5\r\nContent-Length: 6\r\n\r\nhello', b'PUT /api/file?d=0&p=/t6 HTTP/1.1\r\n' + H + C + b'Content-Length: 900000000000000\r\n\r\nhello', b'DELETE / HTTP/1.1\r\n' + H + C + b'\r\n'):
    r = raw(x_, close=True); want(r in (b'-', b'') or re.match(rb'HTTP/1.1 4\d\d|HTTP/1.1 507', r), (x_[:60], r[:60]))
want(not [f for f in os.listdir(d) if re.match(r't\d$', f)], 'nothing came of it')
raw(b'PUT /api/file?d=0&p=/half HTTP/1.1\r\n' + H + C + b'Content-Length: 50000000\r\n\r\n' + b'z' * 3000000, read=False); time.sleep(1)
want(not os.path.exists(d + '/half') and not [f for _, _, fs in os.walk(d) for f in fs if f.startswith('.nxdrop')], 'half a file leaves nothing')
two = raw(b'GET /api/state HTTP/1.1\r\n' + H + C + b'\r\nGET /api/drives HTTP/1.1\r\n' + H + C + b'Connection: close\r\n\r\n'); want(two.count(b'HTTP/1.1 200') == 2, 'two requests at once')
slow = [socket.create_connection(('127.0.0.1', port)) for _ in range(60)]                # many that say nothing, or a bit
for i, s in enumerate(slow[:20]): s.sendall(b'GET / HT')
t = time.time(); want(a.call('GET', '/api/state')[0] == 200 and time.time() - t < 12, 'others go on, %.1f s' % (time.time() - t))
for s in slow: s.close()
rnd = random.Random(4)
for i in range(300): raw(bytes(rnd.choice(b'GET /api?&=%\r\n:\x00\xff0123 HTTP') for _ in range(rnd.randint(1, 300))) + b'\r\n\r\n', close=True, wait=2)
want(a.call('GET', '/api/state')[0] == 200, 'alive after nonsense')

print('several at once, also in one folder')
def many(k):
    e = Dev(); e.cookie = a.cookie; r = random.Random(k)
    for i in range(12):
        n = '/stuff/m%d-%d' % (k, i); x = r.randbytes(r.choice((10, 70000, 5000000)))
        if put(e, 0, n, x)[0] != 200 or e.call('GET', path('file', d=0, p=n))[1] != x: want(False, n)
        elif i % 3 == 0: want(e.call('POST', path('delete', d=0, p=n))[0] == 200, 'delete')
ts = [threading.Thread(target=many, args=(k,)) for k in range(6)]; [t.start() for t in ts]; [t.join() for t in ts]; want(True, '')
print('folders as a ZIP, and deleting them')
def zipped(dev, where, names):
    c, r = dev.j('POST', path('zip', d=0, p=where), '\n'.join(names).encode())
    if c != 200: return c, r, None
    c, b = dev.call('GET', path('zip', id=r['id'])); want(c == 200 and len(b) == r['size'] == int(dev.h['Content-Length']), 'size known before: %d %d' % (len(b), r['size'])); return c, r, b
z_ = d + '/zip me'; os.makedirs(z_ + '/in it/deeper/empty'); os.makedirs(z_ + '/ガラス é')
want_ = {'zip me/zero.bin': b'', 'zip me/one.txt': b'1', 'zip me/in it/deeper/big.bin': os.urandom(5000001), 'zip me/in it/edge.bin': os.urandom(262144), 'zip me/in it/edge2.bin': os.urandom(262145), 'zip me/ガラス é/Patinée 😀.txt': b'hi'}
for i in range(300): want_['zip me/in it/small %03d.txt' % i] = os.urandom(random.randrange(3000))
for n, x in want_.items(): open(d + '/' + n, 'wb').write(x)
c, r, b = zipped(a, '/', ['zip me']); y = zipfile.ZipFile(io.BytesIO(b))
want(r['name'] == 'zip me.zip' and r['files'] == len(want_) and y.testzip() is None, r); want({n: y.read(n) for n in y.namelist() if n[-1] != '/'} == want_, 'contents')
want({n for n in y.namelist() if n[-1] == '/'} == {'zip me/', 'zip me/in it/', 'zip me/in it/deeper/', 'zip me/in it/deeper/empty/', 'zip me/ガラス é/'}, 'folders, the empty one too')
want(quote('zip me.zip') in a.h['Content-Disposition'], 'name'); want(y.getinfo('zip me/one.txt').date_time[0] >= 2026, 'date %s' % (y.getinfo('zip me/one.txt').date_time,))
open(d + '/../nx-t.zip', 'wb').write(b); want(subprocess.run(['unzip', '-tqq', d + '/../nx-t.zip']).returncode == 0, 'unzip finds no fault'); os.remove(d + '/../nx-t.zip')
c, r, b = zipped(a, '/zip me', ['in it', 'one.txt', 'one.txt']); y = zipfile.ZipFile(io.BytesIO(b)); want(r['name'] == 'zip me, 2 items.zip' and 'one.txt' in y.namelist() and 'in it/edge.bin' in y.namelist() and y.testzip() is None, 'some of a folder')
for bad_ in (['../etc'], ['..'], ['a/b'], ['']): want(a.call('POST', path('zip', d=0, p='/'), '\n'.join(bad_).encode() or b'\n')[0] in (400, 413), 'zip of %s' % bad_)
want(a.call('POST', path('zip', d=0, p='/'), b'not there')[0] == 404 and a.call('GET', path('zip', id='f' * 32))[0] == 404 and a.call('GET', path('zip', id=''))[0] == 404, 'nothing there')
want(Dev().call('GET', path('zip', id=r['id']))[0] == 401 and a.call('POST', path('zip', d=0, p='/'), b'zip me', headers={'X-NXDrop': None})[0] == 403, 'not for strangers')
# a file that gets shorter or goes away in between: the download must fail, not lie
for how in ('shorter', 'gone', 'longer'):
    open(z_ + '/log.txt', 'wb').write(b'x' * 5000); c, r = a.j('POST', path('zip', d=0, p='/'), b'zip me')
    if how == 'gone': os.remove(z_ + '/log.txt')
    else: open(z_ + '/log.txt', 'wb').write(b'x' * (100 if how == 'shorter' else 9000))
    try: c, b = a.call('GET', path('zip', id=r['id'])); whole = len(b) == r['size'] and zipfile.ZipFile(io.BytesIO(b)).testzip() is None
    except (http.client.IncompleteRead, zipfile.BadZipFile): whole = False; a.c = None
    want(whole == (how == 'longer'), 'a file that is %s' % how)
os.remove(z_ + '/log.txt')
# over the old limits of ZIP: 65,535 files, 4 GB
m_ = d + '/many'; os.makedirs(m_)
for i in range(70000): open(m_ + '/%d' % i, 'wb').close()
c, r, b = zipped(a, '/', ['many']); y = zipfile.ZipFile(io.BytesIO(b)); want(len(y.namelist()) == 70001 and y.testzip() is None, 'very many files'); shutil.rmtree(m_)
if shutil.disk_usage(d).free > 12 << 30:
    os.makedirs(d + '/huge'); f_ = open(d + '/huge/a.bin', 'wb'); f_.truncate((4 << 30) + 12345); f_.seek(4 << 30); f_.write(b'end'); f_.close(); open(d + '/huge/b.txt', 'wb').write(b'behind it')
    c, r = a.j('POST', path('zip', d=0, p='/'), b'huge'); s_ = http.client.HTTPConnection('127.0.0.1', port, timeout=60); s_.request('GET', path('zip', id=r['id']), headers={'Cookie': a.cookie, 'Host': '127.0.0.1:%d' % port}); g_ = s_.getresponse()
    with open(d + '/../nx-h.zip', 'wb') as o_: shutil.copyfileobj(g_, o_, 1 << 20)
    y = zipfile.ZipFile(d + '/../nx-h.zip'); want(os.path.getsize(d + '/../nx-h.zip') == r['size'] and y.testzip() is None and y.read('huge/b.txt') == b'behind it' and y.getinfo('huge/a.bin').file_size == (4 << 30) + 12345, 'over 4 GB')
    want(subprocess.run(['unzip', '-tqq', d + '/../nx-h.zip']).returncode == 0, 'unzip, over 4 GB'); os.remove(d + '/../nx-h.zip'); shutil.rmtree(d + '/huge')
else: print('    too little room, over 4 GB left out')
n_ = sum(len(x) + len(y_) for _, x, y_ in os.walk(z_)); k_ = a.j('GET', path('inside', d=0, p='/zip me'))[1]; want(k_['files'] + k_['folders'] == n_ and k_['bytes'] == sum(map(len, want_.values())), k_)
for h_ in ({}, {'holds': ''}, {'holds': n_ - 1}, {'holds': 'yes'}, {'holds': 0}): want(a.call('POST', path('delete', d=0, p='/zip me', **h_))[0] == 409 and os.path.exists(z_ + '/one.txt'), 'a full folder stays: %s' % h_)
want('empty' in a.j('POST', path('delete', d=0, p='/zip me'))[1]['error'] and 'changed' in a.j('POST', path('delete', d=0, p='/zip me', holds=1))[1]['error'], 'the right reason')
open(z_ + '/new.txt', 'w').close(); want(a.call('POST', path('delete', d=0, p='/zip me', holds=n_))[0] == 409, 'something has come in since')
want(a.call('POST', path('delete', d=0, p='/zip me', holds=n_ + 1))[0] == 200 and not os.path.exists(z_), 'gone when meant')
os.makedirs(d + '/hollow'); want(a.call('POST', path('delete', d=0, p='/hollow'))[0] == 200, 'an empty folder needs nothing')

print('the name nxdrop.local')
def name_test():
    import struct
    d2 = tempfile.mkdtemp(); P2 = port + 1; ps = []
    def start(pt):
        q = subprocess.Popen([exe, tempfile.mkdtemp(), str(pt), 'name'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, cwd=os.path.dirname(os.path.dirname(exe))); ps.append(q)
        for _ in range(100):
            q.stdin.write('view\n'); q.stdin.flush(); v = q.stdout.readline().split()
            if v[0] == '2' and v[-1] != '-': return v[-1]
            time.sleep(.05)
        return ''
    one = start(P2)
    if not one: print('    no multicast here, left out'); [q.kill() for q in ps]; return
    want(one == 'nxdrop.local:%d-' % P2, one)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(1); s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton('127.0.0.1'))
    def ask(name, extra=b''):
        q = b'\x12\x34' + b'\0\0\0\1\0\0\0\0\0\0' + b''.join(bytes([len(x)]) + x.encode() for x in name.split('.')) + b'\0\0\1\0\1' + extra
        s.sendto(q, ('224.0.0.251', 5353))
        try: return s.recv(1500)
        except socket.timeout: return b''
    r = ask('nxdrop.local'); want(r[:2] == b'\x12\x34' and r[-4:] == socket.inet_aton('127.0.0.1'), 'an answer'); want(ask('NXDROP.local')[-4:] == socket.inet_aton('127.0.0.1'), 'capitals'); want(ask('other.local') == b'', 'not for others')
    try: import dns.message, dns.rdatatype
    except ImportError: print('    dnspython is missing, reading the answers is left out')
    else:                                            # read by somebody else's strict reader, asked as an ordinary program and as another responder would
        for kind in ('A', 'AAAA'):
            m = dns.message.make_query('nxdrop.local', kind); m.flags = 0
            s.sendto(m.to_wire(), ('224.0.0.251', 5353)); r = dns.message.from_wire(s.recv(1500))
            want(r.id == m.id and r.question == m.question and len(r.answer) == 1, '%s: question repeated, one answer' % kind)
            want(r.answer[0].rdtype == (dns.rdatatype.A if kind == 'A' else dns.rdatatype.NSEC), '%s: %s' % (kind, r.answer[0]))
        g = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); g.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); g.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
        g.bind(('', 5353)); g.settimeout(1); g.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton('224.0.0.251') + socket.inet_aton('127.0.0.1')); g.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton('127.0.0.1')); g.setsockopt(socket.IPPROTO_IP, 12, 1)
        m = dns.message.make_query('nxdrop.local', 'A', id=0); m.flags = 0; g.sendto(m.to_wire(), ('224.0.0.251', 5353)); far = 0; ok = False
        try:
            while not ok:
                d, c, _, _ = g.recvmsg(1500, 100)
                if d[2] & 0x80: r = dns.message.from_wire(d, one_rr_per_rrset=True); far = c[0][2][0]; ok = b'\x7f\0\0\1' in d and not r.question
        except socket.timeout: pass
        want(ok, 'answer to everybody'); want(far == 255, 'reaches as RFC 6762 wants: %d' % far); g.close()
    for i in range(400): s.sendto(bytes(random.randrange(256) for _ in range(random.randrange(80))), ('224.0.0.251', 5353)); s.sendto(b'\0\0\0\0\0\5\0\0\0\0\0\0' + bytes(random.choice((0xC0, 12, 0, 63, 5)) for _ in range(40)), ('224.0.0.251', 5353))
    time.sleep(.5); want(ask('nxdrop.local') != b'', 'alive after nonsense')
    for q in ps: q.stdin.write('quit\n'); q.stdin.flush(); want(q.wait(10) == 0, 'closes')
name_test()
print('Wi-Fi goes and comes back, off and on')
tell('gone'); time.sleep(1.5); want(view()['state'] == 3, 'no network'); tell('back'); time.sleep(1.6); want(view()['state'] == 2 and a.call('GET', '/api/state')[0] == 200, 'back again')
tell('stop'); tell('start'); time.sleep(.6); want(a.call('GET', '/api/state')[0] == 401, 'off and on: everybody asks again'); m = Dev('Mac Macintosh');  m.j('POST', '/api/enter'); tell('always'); want(m.j('POST', '/api/enter')[1] == {'in': True} and view()['known'] == 1, 'always')
old = view()['code']; tell('stop'); tell('start'); time.sleep(.6)
want(m.call('GET', '/api/state')[0] == 200 and a.call('GET', '/api/state')[0] == 401, 'always allowed gets in, the others ask again'); want(Dev().j('POST', '/api/enter?k=' + old)[1] != {'in': True}, 'an old code')
tell('forget'); want(m.call('GET', '/api/state')[0] == 401 and not os.path.exists(d + '/switch/NXDrop/devices.txt'), 'forgotten')
q = Dev(); q.j('POST', '/api/enter?k=' + view()['code'])
s = socket.create_connection(('127.0.0.1', port)); s.sendall(b'PUT /api/file?d=0&p=/late HTTP/1.1\r\n' + H + b'Cookie: ' + q.cookie.encode() + b'\r\nX-NXDrop: 1\r\nContent-Length: 90000000\r\n\r\n' + b'q' * 5000000); time.sleep(.3)
t = time.time(); tell('stop'); want(time.time() - t < 2, 'turned off in the middle: %.1f s' % (time.time() - t)); want(not os.path.exists(d + '/late') and not [f for _, _, fs in os.walk(d) for f in fs if f.startswith('.nxdrop')], 'nothing left'); s.close()
want(tell('saves') == 'same', 'saves'); p.stdin.write('quit\n'); p.stdin.flush(); want(p.stdout.readline().strip() == 'bye 0' and p.wait(10) == 0, 'closes')
shutil.rmtree(d); os.remove(os.path.dirname(d) + '/nxd-outside')
print('web: %d checks, %d wrong' % (checks, bad)); sys.exit(bool(bad))
