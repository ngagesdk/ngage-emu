"""A Bluetooth controller for the emulator, with a computer in reach of it that
pairs with PhantomOS and uses its ngage-link (ui/link.c).

    python btsim.py 5601 5602 [KEYFILE]
    ngage-emu run --linux image.bin --bluetooth tcp:127.0.0.1:5601 ...
    ngage-link --transport tcp:127.0.0.1:5602 info

Choose Bluetooth and Pair on the phone; the computer reads the PIN that the
phone shows from what the phone sends. Once "READY" is printed, ngage-link can
use the second port. The key stays in KEYFILE (simkey.bin): with it the
computer connects as soon as the phone can be reached, without Pair.
SDPMAX=N in the environment asks for the services N bytes at a time.
"""
import socket, struct, sys, threading, time, os, queue
hp, lp = int(sys.argv[1]), int(sys.argv[2])
KEYF = sys.argv[3] if len(sys.argv) > 3 else "simkey.bin"
def log(*a): print("%.2f" % (time.time() - T0), *a, flush=True)
T0 = time.time()
srv = socket.create_server(("127.0.0.1", hp)); log("waiting for the emulator")
hci, _ = srv.accept(); hci.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); log("emulator connected")
PEER = bytes.fromhex("112233445566"); H = 0x0021
lock = threading.Lock()
def tx(b):
    with lock: hci.sendall(b)
def ev(code, p): tx(bytes([4, code, len(p)]) + p)
def cc(op, p=b"\0"): ev(0x0E, bytes([1]) + struct.pack("<H", op) + p)
def cs(op, st=0): ev(0x0F, bytes([st, 1]) + struct.pack("<H", op))
st = {"scan": 0, "conn": False, "enc": False}
key = open(KEYF, "rb").read() if os.path.exists(KEYF) else None
evq = queue.Queue()
def need(n, b=b""):
    while len(b) < n:
        d = hci.recv(n - len(b))
        if not d: log("emulator gone"); os._exit(0)
        b += d
    return b
def command(op, p):
    global key
    if op not in (0x0C1A,): log("cmd %04x" % op, p[:20].hex())
    if op == 0x1001: cc(op, bytes([0, 1, 0, 0, 1, 1, 0, 0x48, 2]))
    elif op == 0x1003: cc(op, bytes([0, 0xBF, 0x28, 0x21, 0, 0, 0, 0, 0]))
    elif op == 0x1005: cc(op, bytes([0]) + struct.pack("<HBHH", 339, 0, 4, 0))
    elif op == 0x1009: cc(op, bytes([0]) + bytes.fromhex("aabbccddeeff"))
    elif op == 0x0C1A: st["scan"] = p[0]; log("scan", p[0]); cc(op)
    elif op == 0x0C14: cc(op, bytes([0]) + b"x".ljust(248, b"\0"))
    elif op == 0x0C23: cc(op, bytes([0, 0, 0, 0]))
    elif op == 0x0C38: cc(op, bytes([0, 1]))
    elif op == 0x0C39: cc(op, bytes([0, 1, 0x33, 0x8B, 0x9E]))
    elif op == 0x0C25: cc(op, bytes([0, 0x60, 0]))
    elif op == 0x0409: cs(op); st["conn"] = True; ev(3, bytes([0]) + struct.pack("<H", H) + PEER + bytes([1, 0])); evq.put("connected")
    elif op == 0x040A: cs(op); evq.put("refused")
    elif op == 0x0406: cs(op); ev(5, bytes([0]) + struct.pack("<H", H) + bytes([0x16])); st["conn"] = False; log("DISCONNECTED by the phone"); evq.put("closed")
    elif op == 0x040B: cc(op, bytes([0]) + p[:6]); evq.put(("key", p[6:22]))
    elif op == 0x040C: cc(op, bytes([0]) + p[:6]); evq.put(("key", None))
    elif op == 0x040D: cc(op, bytes([0]) + p[:6]); evq.put(("pin", p[7:7 + p[6]]))
    elif op == 0x040E: cc(op, bytes([0]) + p[:6]); evq.put(("pin", None))
    elif op == 0x0411: cs(op); threading.Thread(target=authenticate, args=(True,)).start()
    elif op == 0x0413: cs(op); encrypt()
    elif op == 0x0419: cs(op); ev(7, bytes([0]) + p[:6] + b"SimPC".ljust(248, b"\0"))
    elif op == 0x041B: cs(op); ev(0x0B, bytes([0]) + p[:2] + bytes([0xBF, 0x28, 0x21, 0, 0, 0, 0, 0]))
    elif op == 0x041D: cs(op); ev(0x0C, bytes([0]) + p[:2] + bytes([1, 0, 0, 0, 0]))
    elif op == 0x041F: cs(op); ev(0x1C, bytes([0]) + p[:2] + b"\0\0")
    elif op == 0x040F: cs(op); ev(0x1D, bytes([0]) + p[:2] + p[2:4])
    elif op in (0x080D, 0x080F, 0x0C37): cc(op, bytes([0]) + p[:2])
    elif op == 0x080C: cc(op, bytes([0]) + p[:2] + b"\0\0")
    elif op == 0x0C35: pass
    else: cc(op, bytes(9 if op & 0xFC00 == 0x1000 else 1))

def encrypt(): st["enc"] = True; ev(8, bytes([0]) + struct.pack("<H", H) + b"\1")
def wait(kind):
    while True:
        e = evq.get(timeout=60)
        if isinstance(e, tuple) and e[0] == kind: return e[1]
        log("skipped", e)
def authenticate(by_phone):
    global key
    ev(0x17, PEER); k = wait("key")
    ok = k is not None and k == key
    if not ok:
        log("no common key, asks for a PIN")
        ev(0x16, PEER); pin = wait("pin")
        if pin is None: log("the phone refuses to pair")
        else:
            log("phone's PIN", pin); key = os.urandom(16); open(KEYF, "wb").write(key)
            ev(0x18, PEER + key + b"\0"); ok = True
    if by_phone: ev(6, bytes([0 if ok else 5]) + struct.pack("<H", H))
    return ok
# --- L2CAP
part = b""; chans = {}; sig = queue.Queue(); nextid = [1]
def l2(cid, d):
    b = struct.pack("<HH", len(d), cid) + d; first = True
    while b or first:
        c, b = b[:339], b[339:]
        tx(b"\2" + struct.pack("<HH", H | (0x2000 if first else 0x1000), len(c)) + c); first = False
def acl(h, d):
    global part
    ev(0x13, bytes([1]) + struct.pack("<HH", H, 1))
    part = d if (h >> 12 & 3) != 1 else part + d
    if len(part) >= 4 and len(part) >= 4 + struct.unpack_from("<H", part)[0]:
        n, cid = struct.unpack_from("<HH", part); d = part[4:4 + n]
        if cid == 1: signal(d)
        elif cid in chans: chans[cid].put(d)
def signal(d):
    while len(d) >= 4:
        code, i, n = struct.unpack_from("<BBH", d); p = d[4:4 + n]; d = d[4 + n:]
        if code == 3 and p[4:6] == b"\0\0": remote[struct.unpack_from("<H", p, 2)[0]] = struct.unpack_from("<H", p)[0]
        if code == 4:
            dc = struct.unpack_from("<H", p)[0]; peer = [k for k in remote if k == dc]
            l2(1, struct.pack("<BBH", 5, i, 6) + struct.pack("<HHH", remote.get(dc, 0), 0, 0)); sig.put(("cfgreq", dc))
        elif code == 6: l2(1, struct.pack("<BBH", 7, i, 4) + p[:4]); chans.get(struct.unpack_from("<H", p)[0], queue.Queue()).put(None)
        elif code == 0x0A: l2(1, struct.pack("<BBHHH", 0x0B, i, 4, struct.unpack("<H", p[:2])[0], 1))
        else: sig.put((code, p))
remote = {}
def l2open(psm, cid):
    chans[cid] = queue.Queue(); l2(1, struct.pack("<BBHHH", 2, 5, 4, psm, cid))
    while True:
        c, p = sig.get(timeout=60)
        if c == 3:
            dc, sc, r, s = struct.unpack("<HHHH", p); log("L2CAP psm %d: result %d status %d" % (psm, r, s))
            if r == 0: break
            if r != 1: raise SystemExit("L2CAP refused")
    remote[cid] = dc; l2(1, struct.pack("<BBH", 4, 6, 4) + struct.pack("<HH", dc, 0)); got = set()
    while got != {"cfgreq", 5}:
        c, p = sig.get(timeout=60); got.add(c)
    return dc
# --- RFCOMM
TAB = []
for i in range(256):
    c = i
    for _ in range(8): c = c >> 1 ^ 0xE0 if c & 1 else c >> 1
    TAB.append(c)
def fcs(b):
    f = 0xFF
    for x in b: f = TAB[f ^ x]
    return 0xFF - f
def rf(dlci, ctl, d=b"", pf=True, credits=None, cr=1):
    a = dlci << 2 | (2 if cr else 0) | 1; c = ctl | (0x10 if pf or credits is not None else 0)
    h = bytes([a, c]) + (bytes([len(d) << 1 | 1]) if len(d) < 128 else struct.pack("<H", len(d) << 1))
    return h + (bytes([credits]) if credits is not None else b"") + d + bytes([fcs(h[:2] if ctl == 0xEF else h)])
def rfparse(b):
    dl, ctl = b[0] >> 2, b[1]; o = 3; n = b[2] >> 1
    if not b[2] & 1: n |= b[3] << 7; o = 4
    cred = None
    if ctl == 0xFF and dl: cred = b[o]; o += 1
    return dl, ctl & 0xEF, cred, b[o:o + n]
def peer():
    while not (st["scan"] == 3 or (key and st["scan"] & 2)): time.sleep(.05)
    if len(sys.argv) > 4: time.sleep(float(sys.argv[4]))
    log("computer calls"); ev(4, PEER + bytes([4, 1, 2, 1])); 
    if evq.get(timeout=60) != "connected": raise SystemExit("not accepted")
    r = l2open(1, 0x40); u = bytes.fromhex("7d4e47a15c2b4c1e9a6f0e4e4c000001")
    pat = b"\x35\x11\x1c" + u; ids = b"\x35\x05\x0a\x00\x00\xff\xff"; cont = b"\0"; ans = b""
    while True:
        q = pat + struct.pack(">H", int(os.environ.get("SDPMAX", "1024"))) + ids + cont
        l2(r, struct.pack(">BHH", 6, 7, len(q)) + q); a = chans[0x40].get(timeout=60); 
        n = struct.unpack_from(">H", a, 5)[0]; ans += a[7:7 + n]; cont = a[7 + n:]
        if cont == b"\0" or a[0] != 7: break
    log("SDP answer", a[0], ans.hex()); i = ans.index(b"\x19\x00\x03\x08"); ch = ans[i + 4]; log("channel", ch)
    for q in (b"\x02\x00\x01\x00\x08" + b"\x35\x03\x19\x11\x01" + b"\0\1\0", b"\x04\x00\x02\x00\x0e\x00\x01\x00\x00\x00\x40" + ids + b"\0", b"\x02\x00\x03\x00\x08" + b"\x35\x03\x19\x11\x05" + b"\0\1\0", b"\x06\0\4\0\1\x35"):
        l2(r, q); log("SDP", q[:1].hex(), "->", chans[0x40].get(timeout=60).hex())
    if not authenticate(False): raise SystemExit("authentication failed")
    encrypt()
    r = l2open(3, 0x41); Q = chans[0x41]; dl = ch << 1
    l2(r, rf(0, 0x2F)); log("mux", rfparse(Q.get(timeout=60)))
    l2(r, rf(0, 0xEF, bytes([0x83, 8 << 1 | 1, dl, 0xF0, 0, 0]) + struct.pack("<H", 330) + bytes([0, 7]), pf=False)); log("PN", rfparse(Q.get(timeout=60)))
    l2(r, rf(dl, 0x2F)); credit = [7]; have = threading.Condition(); up = threading.Event(); sock = [None]
    def reader():
        left = 7
        while True:
            b = Q.get()
            if b is None: log("RFCOMM closed"); os._exit(0)
            d, c, cred, data = rfparse(b)
            if d == 0 and c == 0xEF:
                if data[0] & 0xFE == 0xE2: l2(r, rf(0, 0xEF, bytes([0xE1]) + data[1:], pf=False)); up.set()
                else: log("mux msg", data.hex())
            elif c == 0x63: log("UA", d); l2(r, rf(0, 0xEF, bytes([0xE3, 5, dl << 2 | 3, 0x8D]), pf=False))
            elif c in (0x43, 0x0F): log("DISC/DM", d); l2(r, rf(d, 0x63, cr=0)); os._exit(0)
            elif d == dl:
                if cred:
                    with have: credit[0] += cred; have.notify()
                if data:
                    left -= 1
                    if sock[0]:
                        try: sock[0].sendall(data)
                        except OSError: pass
                    if left <= 3: l2(r, rf(dl, 0xEF, b"", credits=7)); left += 7
    threading.Thread(target=reader, daemon=True).start()
    if not up.wait(60): raise SystemExit("no MSC")
    s = socket.create_server(("127.0.0.1", lp)); log("READY: ngage-link can use port", lp)
    while True:
        c, _ = s.accept(); sock[0] = c; c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); log("ngage-link connected")
        while True:
            try: d = c.recv(330)
            except OSError: d = b""
            if not d: break
            with have:
                while not credit[0]:
                    if not have.wait(60): log("no credits"); os._exit(1)
                credit[0] -= 1
            l2(r, rf(dl, 0xEF, d, pf=False))
        log("ngage-link done")
def run():
    try: peer()
    except BaseException as e: log("PEER ENDED:", type(e).__name__, e); os._exit(1)
threading.Thread(target=run, daemon=True).start()
while True:
    t = need(1)[0]
    if t == 1: h = need(3); command(struct.unpack_from("<H", h)[0], need(h[2]))
    elif t == 2: h = need(4); a, n = struct.unpack("<HH", h); acl(a, need(n))
    else: log("type?", t); os._exit(1)
