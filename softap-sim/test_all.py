"""Kiem tra: 1 ESP32 trung tam + cac ESP32 kiosk dang mo phong. Chay: python test_all.py KIOSK-02 [KIOSK-03]
Doc Serial qua cong RFC2217: 4000 gateway, 4001 KIOSK-02, 4002 KIOSK-03. Gui OFF/ON cho gateway.
  B1  ca 2 kiosk hien QR, dung ID cua minh, HMAC dung, 2 ma khac nhau, khop ma gateway gui
  B2  ma doi theo tung luot 30s
  B3  tat gateway -> ca 2 kiosk khong nhan ma nao va tu an QR
  B4  bat lai -> ca 2 kiosk nhan ma moi (HMAC dung), gateway thay ca 2 online
Chay: python test_all.py
"""
import hashlib, hmac, queue, re, socket, sys, threading, time

sys.stdout.reconfigure(encoding="utf-8")
KIOSKS = sys.argv[1:] or ["KIOSK-02"]   # moi kiosk mot cong: 4001, 4002, ...
PORTS = {"GATEWAY": 4000, **{k: 4001 + i for i, k in enumerate(KIOSKS)}}
SECRETS = {f"KIOSK-0{i}": f"secret-kiosk-0{i}" for i in range(1, 5)}
events, socks, sent = queue.Queue(), {}, {}
results = []


def strip_telnet(buf):
    out, i = bytearray(), 0
    while i < len(buf):
        b = buf[i]
        if b == 255 and i + 1 < len(buf):
            c = buf[i + 1]
            if c == 255: out.append(255); i += 2
            elif c == 250:
                j = buf.find(b"\xff\xf0", i); i = len(buf) if j < 0 else j + 2
            elif c in (251, 252, 253, 254): i += 3
            else: i += 2
        else: out.append(b); i += 1
    return bytes(out)


def reader(name, port):
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    s.settimeout(1); socks[name] = s; pend = b""
    while True:
        try: d = s.recv(4096)
        except socket.timeout: continue
        except OSError: return
        if not d: return
        pend += strip_telnet(d)
        while b"\n" in pend:
            line, pend = pend.split(b"\n", 1)
            t = line.decode(errors="replace").strip()
            if t: events.put((time.time(), name, t))


def next_event(deadline):
    try: ts, name, t = events.get(timeout=max(0.1, deadline - time.time()))
    except queue.Empty: return None
    print(f"{name:8}| {t}")
    m = re.search(r"gui (KIOSK-\d+): (OJT\|\S+)", t)
    if name == "GATEWAY" and m: sent.setdefault(m.group(1), set()).add(m.group(2))
    return ts, name, t


def qr_of(name, t):
    m = re.search(r"QR moi tu gateway: (OJT\|\S+)", t)
    return m.group(1) if m else None


def sig_ok(p):
    _, kid, step, sig = p.split("|")
    return hmac.new(SECRETS[kid].encode(), f"OJT|{kid}|{step}".encode(), hashlib.sha256).hexdigest()[:16] == sig


def check(label, ok, note=""):
    results.append((label, ok)); print(f"   -> [{'DAT' if ok else 'LOI'}] {label} {note}")


for n, p in PORTS.items():
    threading.Thread(target=reader, args=(n, p), daemon=True).start()
time.sleep(1.5)

print("== B1+B2: cho moi kiosk nhan 2 ma lien tiep ==")
codes = {k: [] for k in KIOSKS}
end = time.time() + 300
while time.time() < end and not all(len(v) >= 2 for v in codes.values()):
    e = next_event(end)
    if e and e[1] in KIOSKS and qr_of(*e[1:]): codes[e[1]].append(qr_of(*e[1:]))
for k in KIOSKS:
    v = codes[k]
    check(f"{k} hien QR", len(v) >= 1, str(v[:2]))
    check(f"{k} chi nhan ma co ID cua chinh no", all(p.split("|")[1] == k for p in v))
    check(f"{k} ma co HMAC dung", bool(v) and all(sig_ok(p) for p in v))
    check(f"{k} ma doi theo luot 30s", len(v) >= 2 and int(v[1].split("|")[2]) > int(v[0].split("|")[2]))
if len(KIOSKS) >= 2:
  same_step = {p.split("|")[2] for p in codes["KIOSK-02"]} & {p.split("|")[2] for p in codes["KIOSK-03"]}
  check("2 kiosk co ma KHAC nhau trong cung luot", bool(same_step) and all(
    [p for p in codes["KIOSK-02"] if p.split("|")[2] == s] != [p for p in codes["KIOSK-03"] if p.split("|")[2] == s]
    for s in same_step))

print("\n== B3: TAT gateway ==")
socks["GATEWAY"].sendall(b"OFF\r\n")
t_off, hidden, got_while_off = time.time(), {}, []
end = time.time() + 300
while time.time() < end and len(hidden) < 2:
    e = next_event(end)
    if not e: continue
    ts, name, t = e
    if name in KIOSKS and qr_of(name, t) and ts > t_off + 3: got_while_off.append((name, t))
    if name in KIOSKS and "an QR" in t: hidden[name] = ts - t_off
for k in KIOSKS:
    check(f"{k} tu an QR khi mat gateway", k in hidden, f"(sau {hidden.get(k, 0):.0f}s that)")
check("khong kiosk nao nhan ma khi gateway tat", not got_while_off, str(got_while_off))

print("\n== B4: BAT lai gateway ==")
socks["GATEWAY"].sendall(b"ON\r\n")
t_on, back, online = time.time(), {}, set()
end = time.time() + 240
while time.time() < end and (len(back) < 2 or len(online) < 2):
    e = next_event(end)
    if not e: continue
    ts, name, t = e
    if name in KIOSKS and qr_of(name, t) and name not in back: back[name] = (qr_of(name, t), ts - t_on)
    m = re.search(r"Kiosk online: (KIOSK-\d+)", t)
    if name == "GATEWAY" and m and ts > t_on: online.add(m.group(1))
for k in KIOSKS:
    p, dt = back.get(k, (None, 0))
    check(f"{k} co QR moi sau khi bat lai", p is not None, f"(sau {dt:.0f}s that)")
    check(f"{k} ma moi HMAC dung", bool(p) and sig_ok(p) and p.split("|")[1] == k)
check("gateway thay ca 2 kiosk online lai", online >= set(KIOSKS), str(sorted(online)))

# So khop o cuoi: nhat ky cua gateway (cong khac) co the toi cham hon nhat ky kiosk
for k in KIOSKS:
    allq = codes[k] + ([back[k][0]] if back.get(k, (None,))[0] else [])
    check(f"{k} moi ma hien len deu dung la ma gateway da gui", bool(allq) and all(p in sent.get(k, set()) for p in allq))

print("\n=== KET QUA ===")
for label, ok in results: print(f"  [{'DAT' if ok else 'LOI'}] {label}")
fails = sum(1 for _, ok in results if not ok)
print(f"\n{len(results) - fails}/{len(results)} muc DAT")
sys.exit(1 if fails else 0)
