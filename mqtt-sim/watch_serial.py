"""Doc Serial cua ca 2 ESP32 dang mo phong (cong RFC2217 trong wokwi.toml) va kiem tra:
- kiosk nhan dung ma gateway gui cho no
- chu ky HMAC dung (tinh lai bang thu vien hmac cua Python)
Chay: python watch_serial.py [so_giay]
"""
import hashlib, hmac, re, socket, sys, threading, time

sys.stdout.reconfigure(encoding="utf-8")
DURATION = int(sys.argv[1]) if len(sys.argv) > 1 else 70
PORTS = {"GATEWAY": 4000, "KIOSK-02": 4001, "KIOSK-03": 4002}
SECRETS = {f"KIOSK-0{i}": f"secret-kiosk-0{i}" for i in range(1, 5)}
lines = {k: [] for k in PORTS}


def strip_telnet(buf: bytes) -> bytes:
    out, i = bytearray(), 0
    while i < len(buf):
        b = buf[i]
        if b == 255 and i + 1 < len(buf):          # IAC
            cmd = buf[i + 1]
            if cmd == 255: out.append(255); i += 2
            elif cmd == 250:                        # SB ... IAC SE
                j = buf.find(b"\xff\xf0", i)
                i = len(buf) if j < 0 else j + 2
            elif cmd in (251, 252, 253, 254): i += 3
            else: i += 2
        else:
            out.append(b); i += 1
    return bytes(out)


def reader(name, port):
    try:
        s = socket.create_connection(("127.0.0.1", port), timeout=5)
    except OSError as e:
        print(f"[{name}] khong mo duoc cong {port}: {e}"); return
    s.settimeout(1)
    end, pending = time.time() + DURATION, b""
    while time.time() < end:
        try:
            data = s.recv(4096)
        except socket.timeout:
            continue
        if not data: break
        pending += strip_telnet(data)
        while b"\n" in pending:
            line, pending = pending.split(b"\n", 1)
            t = line.decode(errors="replace").strip()
            if t:
                lines[name].append(t); print(f"{name:8}| {t}")
    s.close()


threads = [threading.Thread(target=reader, args=(n, p)) for n, p in PORTS.items()]
[t.start() for t in threads]; [t.join() for t in threads]

sent = {}
for l in lines["GATEWAY"]:
    m = re.search(r"gui (KIOSK-\d+): (OJT\|\S+)", l)
    if m: sent.setdefault(m.group(1), set()).add(m.group(2))
got = [re.search(r"QR moi tu gateway: (OJT\|\S+)", l).group(1) for k in ("KIOSK-02", "KIOSK-03") for l in lines[k] if "QR moi tu gateway" in l]

def sig_ok(p):
    _, kid, step, sig = p.split("|")
    return hmac.new(SECRETS[kid].encode(), f"OJT|{kid}|{step}".encode(), hashlib.sha256).hexdigest()[:16] == sig

print("\n=== KET QUA ===")
print("Ma kiosk hien len man hinh:", len(got))
for p in got:
    kid = p.split("|")[1]
    print(f"  {p}  | gateway co gui cho {kid}: {p in sent.get(kid, set())}  | HMAC dung: {sig_ok(p)}")
print("Gateway bao kiosk online:", [l for l in lines["GATEWAY"] if "online" in l])
