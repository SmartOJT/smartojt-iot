"""Kiem chung DOC LAP cac thiet bi ao SmartOJT.

- Ket noi broker.hivemq.com qua TCP 1883 (DUNG cong ESP32 dung), khong qua trinh duyet.
- Nghe <PREFIX>/qr/# va <PREFIX>/hb/# trong N giay.
- Tu tinh lai HMAC-SHA256 bang thu vien hmac cua Python, so voi chu ky trong ma.
- Gia lam KIOSK-04: gui heartbeat de xem gateway tren web co dem them khong.
Chi dung thu vien chuan, khong can cai gi.
"""
import hashlib, hmac, socket, struct, sys, time

sys.stdout.reconfigure(encoding="utf-8")
HOST, PORT = "broker.hivemq.com", 1883
PREFIX = "smartojt-demo-k7q2"
SECRETS = {f"KIOSK-0{i}": f"secret-kiosk-0{i}" for i in range(1, 5)}
DURATION = int(sys.argv[1]) if len(sys.argv) > 1 else 40
FAKE_ID = "KIOSK-04"


def enc_len(n):
    out = bytearray()
    while True:
        b = n % 128; n //= 128
        out.append(b | (128 if n else 0))
        if not n: return bytes(out)

def s(x):
    b = x.encode(); return struct.pack("!H", len(b)) + b

def pkt(t, body):
    return bytes([t]) + enc_len(len(body)) + body

def read_pkt(sock):
    h = sock.recv(1)
    if not h: raise ConnectionError("closed")
    mult, ln = 1, 0
    while True:
        b = sock.recv(1)[0]; ln += (b & 127) * mult; mult *= 128
        if not b & 128: break
    body = b""
    while len(body) < ln: body += sock.recv(ln - len(body))
    return h[0], body


sock = socket.create_connection((HOST, PORT), timeout=10)
sock.sendall(pkt(0x10, s("MQTT") + bytes([4, 2, 0, 60]) + s(f"ojt-verify-py-{int(time.time())}")))
t, b = read_pkt(sock)
assert t >> 4 == 2 and b[1] == 0, "CONNACK loi"
print(f"[TCP 1883] Da ket noi {HOST}")
sock.sendall(pkt(0x82, struct.pack("!H", 1) + s(f"{PREFIX}/qr/#") + b"\0" + s(f"{PREFIX}/hb/#") + b"\0"))

sock.settimeout(1)
end = time.time() + DURATION
last_hb = 0
seen = {}           # kiosk -> set(payload)
bad = 0
hb_from = set()
while time.time() < end:
    if time.time() - last_hb > 2:
        sock.sendall(pkt(0x30, s(f"{PREFIX}/hb/{FAKE_ID}") + b"1")); last_hb = time.time()
    try:
        t, body = read_pkt(sock)
    except socket.timeout:
        continue
    if t >> 4 != 3: continue
    tl = struct.unpack("!H", body[:2])[0]
    topic = body[2:2 + tl].decode(); p = 2 + tl
    if (t >> 1) & 3: p += 2
    msg = body[p:].decode()
    retained = bool(t & 1)
    if "/hb/" in topic:
        kid = topic.rsplit("/", 1)[1]
        if kid != FAKE_ID and kid not in hb_from:
            hb_from.add(kid); print(f"  heartbeat tu {kid}")
        continue
    kid = topic.rsplit("/", 1)[1]
    payload, epoch = msg.split("\n")
    _, pid, step, sig = payload.split("|")
    expect = hmac.new(SECRETS[pid].encode(), f"OJT|{pid}|{step}".encode(), hashlib.sha256).hexdigest()[:16]
    ok = (sig == expect) and pid == kid and int(step) == int(epoch) // 30
    bad += 0 if ok else 1
    age = int(time.time()) // 30 - int(step)
    if payload not in seen.setdefault(kid, set()):
        seen[kid].add(payload)
        print(f"  {kid}: {payload}  {'retained' if retained else 'moi    '}  "
              f"tre {age} luot  HMAC {'DUNG' if ok else 'SAI'}")

sock.sendall(bytes([0xE0, 0])); sock.close()
print("\n=== TONG KET ===")
for k in sorted(seen): print(f"{k}: {len(seen[k])} ma khac nhau")
all_codes = [c for v in seen.values() for c in v]
print("Ma cua cac kiosk khac nhau:", len(set(c.split('|')[3] for c in all_codes)) == len(all_codes))
print("So ma sai chu ky:", bad)
print("Heartbeat nghe duoc tu:", sorted(hb_from))
