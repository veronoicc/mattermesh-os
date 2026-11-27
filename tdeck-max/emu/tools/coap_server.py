#!/usr/bin/env python3
"""Tiny CoAP (RFC 7252/7959/7641) test server for emu/tests/lte_coap_max.sh. Usage: coap_server.py <port>. Stdlib only."""
import socket, struct, sys, time

CON, NON, ACK, RST = 0, 1, 2, 3
LARGE = bytes(ord('0') + i % 10 for i in range(2500))


def parse(d):
    if len(d) < 4 or d[0] >> 6 != 1 or (d[0] & 15) > 8:
        return None
    t, tkl, code, mid = (d[0] >> 4) & 3, d[0] & 15, d[1], struct.unpack(">H", d[2:4])[0]
    tok, i, num, opts = d[4:4 + tkl], 4 + tkl, 0, []
    while i < len(d) and d[i] != 0xFF:
        dl, ln = d[i] >> 4, d[i] & 15
        i += 1
        if dl == 13: dl = d[i] + 13; i += 1
        elif dl == 14: dl = struct.unpack(">H", d[i:i + 2])[0] + 269; i += 2
        if ln == 13: ln = d[i] + 13; i += 1
        elif ln == 14: ln = struct.unpack(">H", d[i:i + 2])[0] + 269; i += 2
        num += dl
        opts.append((num, d[i:i + ln]))
        i += ln
    return t, code, mid, tok, opts, d[i + 1:] if i < len(d) else b""


def uint(n):
    return n.to_bytes((n.bit_length() + 7) // 8, "big")


def build(t, code, mid, tok, opts=(), payload=b""):
    out = bytes([0x40 | t << 4 | len(tok), code]) + struct.pack(">H", mid) + tok
    prev = 0
    for num, v in sorted(opts, key=lambda o: o[0]):
        dl, ln = num - prev, len(v)
        prev = num
        hdr, ext = bytearray(1), b""
        for shift, x in ((4, dl), (0, ln)):
            if x < 13: hdr[0] |= x << shift
            elif x < 269: hdr[0] |= 13 << shift; ext += bytes([x - 13])
            else: hdr[0] |= 14 << shift; ext += struct.pack(">H", x - 269)
        out += bytes(hdr) + ext + v
    return out + (b"\xff" + payload if payload else b"")


def opt(opts, n):
    for k, v in opts:
        if k == n: return v
    return None


def main():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", int(sys.argv[1])))
    s.settimeout(0.1)
    print("COAP_SERVER ready", flush=True)
    mid, body, obs = [int(time.time()) & 0xFFFF], b"", {}  # obs: addr -> [token, seq, next time, last notify mid]
    def nid():
        mid[0] = (mid[0] + 1) & 0xFFFF
        return mid[0]
    while True:
        now = time.time()
        for a, o in list(obs.items()):
            if now >= o[2]:
                o[1] += 1; o[2] = now + 1; o[3] = nid()
                s.sendto(build(NON, 0x45, o[3], o[0], [(6, uint(o[1])), (12, b"")], b"n=%d" % o[1]), a)
        try:
            d, a = s.recvfrom(2048)
        except socket.timeout:
            continue
        m = parse(d)
        if not m: continue
        t, code, mid_in, tok, opts, pl = m
        if t == RST:
            for k, o in list(obs.items()):
                if k == a and o[3] == mid_in: del obs[k]
            continue
        if t == ACK: continue
        rt = ACK if t == CON else NON
        rid = mid_in if t == CON else nid()
        if code == 0:
            s.sendto(build(RST, 0, mid_in, b""), a); continue
        path = "/" + "/".join(v.decode() for k, v in opts if k == 11)
        def reply(c, o=(), p=b""): s.sendto(build(rt, c, rid, tok, o, p), a)
        if code == 1 and path == "/hello": reply(0x45, [(12, b"")], b"hello")
        elif code == 1 and path == "/large":
            b2 = opt(opts, 23); v = int.from_bytes(b2, "big") if b2 is not None else 6
            szx, num = v & 7, v >> 4
            sz = 16 << szx
            chunk = LARGE[num * sz:(num + 1) * sz]
            more = (num + 1) * sz < len(LARGE)
            reply(0x45, [(4, b"e1"), (23, uint(num << 4 | more << 3 | szx))], chunk)
        elif code == 2 and path == "/echo":
            b1 = opt(opts, 27)
            if b1 is None: v = 6; num = 0; more = 0
            else: v = int.from_bytes(b1, "big"); num, more = v >> 4, (v >> 3) & 1
            if num == 0: body = b""
            body += pl
            if more: reply(0x5F, [(27, uint(v))])
            else: reply(0x44, [(27, uint(v & ~8))] if b1 is not None else [], b"got %d bytes" % len(body))
        elif code == 1 and path == "/obs":
            o = opt(opts, 6)
            if o is not None and int.from_bytes(o, "big") == 0:
                obs[a] = [tok, 1, now + 1, 0]
                reply(0x45, [(6, uint(1)), (12, b"")], b"n=1")
            else:
                obs.pop(a, None); reply(0x45, [(12, b"")], b"n=0")
        else: reply(0x84)


main()
