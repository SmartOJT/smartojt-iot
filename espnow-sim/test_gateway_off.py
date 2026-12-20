"""Kich ban: tat gateway -> kiosk phai an QR khi ma het han -> bat lai -> kiosk nhan ma moi.
Dieu khien gateway bang lenh OFF/ON qua cong Serial RFC2217 (4000), doc kiosk qua 4001.
Chay khi mo phong dang chay va tab Wokwi Simulator dang hien: python test_gateway_off.py
"""
import hashlib, hmac, queue, re, socket, sys, threading, time

sys.stdout.reconfigure(encoding="utf-8")
SECRETS = {f"KIOSK-0{i}": f"secret-kiosk-0{i}" for i in range(1, 5)}
events = queue.Queue()
socks = {}


def strip_telnet(buf: bytes) -> bytes:
    out, i = bytearray(), 0
    while i < len(buf):
        b = buf[i]
        if b == 255 and i + 1 < len(buf):
            cmd = buf[i + 1]
            if cmd == 255: out.append(255); i += 2
            elif cmd == 250:
                j = buf.find(b"\xff\xf0", i); i = len(buf) if j < 0 else j + 2
            elif cmd in (251, 252, 253, 254): i += 3
            else: i += 2
        else:
            out.append(b); i += 1
    return bytes(out)


def reader(name, port):
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    s.settimeout(1); socks[name] = s
    pending = b""
    while True:
        try: data = s.recv(4096)
        except socket.timeout: continue
        except OSError: return
        if not data: return
        pending += strip_telnet(data)
        while b"\n" in pending:
            line, pending = pending.split(b"\n", 1)
            t = line.decode(errors="replace").strip()
            if t: events.put((time.time(), name, t))


def wait_for(pattern, who, timeout):
    end = time.time() + timeout
    while time.time() < end:
        try: ts, name, t = events.get(timeout=end - time.time())
        except queue.Empty: break
        print(f"{name:8}| {t}")
        if name == who and re.search(pattern, t): return ts, t
    return None, None


def sig_ok(p):
    _, kid, step, sig = p.split("|")
    return hmac.new(SECRETS[kid].encode(), f"OJT|{kid}|{step}".encode(), hashlib.sha256).hexdigest()[:16] == sig


for n, p in {"GATEWAY": 4000, "KIOSK": 4001}.items():
    threading.Thread(target=reader, args=(n, p), daemon=True).start()
time.sleep(1)

ok = {}
print("== B1: cho kiosk dang co QR ==")
_, t = wait_for(r"QR moi tu gateway", "KIOSK", 90)
ok["kiosk co QR truoc khi tat"] = t is not None
before = t.split(": ", 1)[1] if t else None

print("\n== B2: TAT gateway ==")
socks["GATEWAY"].sendall(b"OFF\r\n")
t_off, t = wait_for(r"TAT GATEWAY", "GATEWAY", 15)
ok["gateway nhan lenh tat"] = t is not None

print("\n== B3: cho kiosk an QR (ma het han + 5s an toan) ==")
got_qr_while_off = False
t_hide, hide = None, None
end = time.time() + 120
while time.time() < end:
    try: ts, name, line = events.get(timeout=1)
    except queue.Empty: continue
    print(f"{name:8}| {line}")
    if name == "KIOSK" and "QR moi tu gateway" in line: got_qr_while_off = True
    if name == "KIOSK" and "an QR" in line: t_hide, hide = ts, line; break
ok["kiosk an QR khi mat gateway"] = hide is not None
ok["kiosk KHONG nhan ma nao khi gateway tat"] = not got_qr_while_off

print("\n== B4: BAT lai gateway ==")
socks["GATEWAY"].sendall(b"ON\r\n")
t_on, _ = wait_for(r"BAT GATEWAY", "GATEWAY", 15)
t_new, t = wait_for(r"QR moi tu gateway", "KIOSK", 30)
after = t.split(": ", 1)[1] if t else None
ok["kiosk nhan ma moi sau khi bat lai"] = after is not None
if after: ok["ma moi co HMAC dung"] = sig_ok(after)
if before and after: ok["ma moi khac ma cu"] = after != before
_, t = wait_for(r"Kiosk online: KIOSK-02", "GATEWAY", 20)
ok["gateway thay kiosk online lai"] = t is not None

print("\n=== KET QUA ===")
if t_off and t_hide: print(f"Tu luc tat den luc kiosk an QR: {t_hide - t_off:.1f}s (thoi gian that)")
if t_on and t_new: print(f"Tu luc bat lai den luc kiosk co QR: {t_new - t_on:.1f}s (thoi gian that)")
for k, v in ok.items(): print(f"  [{'DAT' if v else 'LOI'}] {k}")
