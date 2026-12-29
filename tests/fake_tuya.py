"""Pretend Tuya switches and a pretend Tuya cloud, for testing without hardware.

Needs: pip install tinytuya. The messages are packed by TinyTuya, an independent
implementation, so the app is checked against something it did not write itself.
"""
import hashlib, hmac, json, os, socket, threading, time
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlparse

from tinytuya import TuyaMessage
from tinytuya.core import crypto_helper as ch, header as H, message_helper as mh

PORT, CLOUD = 16668, 18080
ID, SECRET = "test-access-id", "test-access-secret"
SWITCHES = [  # ip, version, key, id, name, state, wants the alternate status request
    ("127.0.0.2", 3.3, "0123456789abcdef", "a" * 20, "Living room", {"1": True, "2": False, "3": False, "9": 0}, False),
    ("127.0.0.3", 3.3, "abcdef0123456789", "b" * 22, "Bedroom", {"1": False}, True),
    ("127.0.0.4", 3.4, "0011223344556677", "c" * 22, "Kitchen", {"1": True}, False),
    ("127.0.0.5", 3.5, "7766554433221100", "d" * 22, "Porch", {"1": False, "2": True}, False),
    ("127.0.0.6", 3.3, "irirkeykeykeykey", "e" * 22, "IR remote", {"101": 285, "102": 65}, False),
]
HUB = "e" * 22
AC = {"ac1": {"power": "0", "mode": "0", "temp": "25", "wind": "2"}, "ac2": {"power": "0", "mode": "0", "temp": "24", "wind": "0"}}


def serve(ip, ver, key, dev_id, _name, state, alternate):
    real = key.encode()

    def talk(c):
        k, buf, nonces = real, b"", None

        def reply(seq, cmd, body, head=False):
            v = str(ver).encode() + bytes(12) if head else b""
            if ver == 3.5:
                m = TuyaMessage(seq, cmd, 0, v + body, 0, True, H.PREFIX_6699_VALUE, True)
                return c.sendall(mh.pack_message(m, hmac_key=k))
            if ver == 3.4:
                enc = ch.AESCipher(k).encrypt(v + body, False) if body else b""
            else:
                enc = v + ch.AESCipher(k).encrypt(body, False) if body else b""
            m = TuyaMessage(seq, cmd, None, bytes(4) + enc, 0, True, H.PREFIX_55AA_VALUE, False)
            c.sendall(mh.pack_message(m, hmac_key=k if ver == 3.4 else None))

        while True:
            data = c.recv(4096)
            if not data or os.path.exists("/tmp/away"):  # pretend the PC has left the house
                c.close()
                return
            buf += data
            while len(buf) >= 18 and len(buf) >= mh.parse_header(buf).total_length:
                n = mh.parse_header(buf).total_length
                m = mh.unpack_message(buf[:n], hmac_key=k if ver >= 3.4 else None, no_retcode=True)
                buf = buf[n:]
                assert m.crc_good, f"{ip}: bad checksum"
                p = m.payload
                if ver < 3.5:
                    if ver == 3.3 and p[:3] == b"3.3":
                        p = p[15:]
                    p = ch.AESCipher(k).decrypt(p, False, decode_text=False)
                if m.cmd == 3:
                    mine = os.urandom(16)
                    nonces = (p, mine)
                    reply(m.seqno, 4, mine + hmac.new(real, p, hashlib.sha256).digest())
                    continue
                if m.cmd == 5:
                    assert p == hmac.new(real, nonces[1], hashlib.sha256).digest(), "bad handshake"
                    mix = bytes(a ^ b for a, b in zip(*nonces))
                    aes = ch.AESCipher(real)
                    k = aes.encrypt(mix, False, pad=False) if ver == 3.4 else aes.encrypt(mix, use_base64=False, pad=False, iv=nonces[0][:12])[12:28]
                    continue
                if p[:2] == b"3.":
                    p = p[15:]
                q = json.loads(p)
                dps = q.get("dps") or q.get("data", {}).get("dps")
                if m.cmd == 10 and alternate:
                    reply(m.seqno, 10, b"json obj data unvalid")
                elif m.cmd in (10, 16) or (m.cmd == 13 and alternate):
                    reply(m.seqno, m.cmd, json.dumps({"dps": state}).encode())
                elif m.cmd in (7, 13):
                    print(f"SET {ip} {dps}", flush=True)
                    state.update(dps)
                    reply(m.seqno, m.cmd, b"")
                    reply(0, 8, json.dumps({"protocol": 4, "t": 1, "data": {"dps": dps}} if ver >= 3.4 else {"dps": dps}).encode(), True)

    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((ip, PORT))
    s.listen()
    while True:
        threading.Thread(target=talk, args=(s.accept()[0],), daemon=True).start()


class Cloud(BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def do_POST(self): self.do_GET(self.rfile.read(int(self.headers["Content-Length"])))

    def do_GET(self, sent=b""):
        h, path = self.headers, self.path
        token = h.get("access_token", "")
        text = h["client_id"] + token + h["t"] + self.command + "\n" + hashlib.sha256(sent).hexdigest() + "\n\n" + path
        good = hmac.new(SECRET.encode(), text.encode(), hashlib.sha256).hexdigest().upper()
        if os.path.exists("/tmp/no_iot_core") and "token" not in path:
            r = {"success": False, "code": 28841001, "msg": "No permissions"}
        elif h["sign"] != good:
            r = {"success": False, "code": 1004, "msg": "sign invalid"}
        elif "/token" in path:
            r = {"success": True, "result": {"access_token": "tok"}}
        elif "associated-users" in path:  # two pages
            second = "last_row_key" in path
            part = SWITCHES[2:] if second else SWITCHES[:2]
            devs = [{"id": s[3], "name": s[4], "local_key": s[2]} for s in part]
            for d in devs:
                d["online"] = d["id"][0] != "d"  # the porch has lost its Wi-Fi
                d["status"] = [{"code": f"switch_{k}", "value": v} for s in SWITCHES if s[3] == d["id"] for k, v in s[5].items()]
                if d["id"] == HUB:
                    d["category"] = "wnykq"
            if second:
                devs += [{"id": a, "name": a, "local_key": "irirkeykeykeykey", "category": "infrared_ac"} for a in AC]
                devs.append({"id": "cam", "name": "Camera", "local_key": "f" * 16})
            r = {"success": True, "result": {"devices": devs, "has_more": not second, "last_row_key": "a|b"}}
        elif os.path.exists("/tmp/no_ir") and "infrared" in path:
            r = {"success": False, "code": 28841105, "msg": "No permissions. This project is not authorized to call this API"}
        elif path.endswith("/commands"):
            who = next(s for s in SWITCHES if s[3] == path.split("/")[4])
            for q in json.loads(sent)["commands"]:
                who[5][q["code"].split("_")[1]] = q["value"]
                print(f"CLOUD {who[4]} {q}", flush=True)
            r = {"success": True, "result": True}
        elif path.endswith("/remotes"):
            r = {"success": True, "result": [{"remote_id": a, "remote_name": n, "category_id": "5", "remote_index": i} for a, n, i in (("ac1", "Bedroom air-con", 11), ("ac2", "Hall air-con", 12))] + [{"remote_id": "tv", "remote_name": "TV", "category_id": "2", "remote_index": 3}]}
        elif "automations/infrared" in path:
            fans = [{"fan": f} for f in (1, 2, 3)]
            r = {"success": True, "result": {"is_ac": True, "mode_range": [{"mode": m, "temperature_range": [{"temperature": t, "fan_range": fans} for t in range(18, 31)]} for m in (0, 3, 4)]}} if "ac1" in path else {"success": False, "code": 1, "msg": "none"}
        elif path.endswith("/ac/status"):
            r = {"success": True, "result": AC[path.split("/")[5]]}
        elif path.endswith("scenes/command"):
            q = json.loads(sent)
            assert all(type(v) is int for v in q.values()), "Tuya ignores text values"
            who = path.split("/")[5]
            if who == "ac2":
                r = {"success": False, "code": 30100, "msg": "not matched"}
            else:
                who = who if who != "testing" else {12: "ac2"}[q["remote_index"]]
                AC[who] = {k: str(q[k]) for k in ("power", "mode", "temp", "wind")}
                print(f"AC {who} {AC[who]}", flush=True)
                r = {"success": True, "result": True}
        elif path.endswith("shadow/properties"):
            r = {"success": True, "result": {"properties": [{"code": "va_temperature", "value": 274}, {"code": "va_humidity", "value": 61}]}}
        else:
            dev = urlparse(path).path.split("/")[3]
            fs = [{"code": f"switch_{d}", "dp_id": int(d)} for s in SWITCHES if s[3] == dev for d, v in s[5].items() if isinstance(v, bool)]
            if dev == HUB:
                fs = [{"code": "va_temperature", "dp_id": 101, "values": '{"scale":1}'}, {"code": "va_humidity", "dp_id": 102, "values": "{}"}]
            r = {"success": True, "result": {"functions": fs or [{"code": "basic_flip", "dp_id": 101}], "status": []}}
        print("CALL", path.split("?")[0][:60], flush=True)
        body = json.dumps(r).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)


def announce():
    """What real switches do every few seconds."""
    from tinytuya.core.udp_helper import udpkey
    while True:
        for ip, ver, _k, dev_id, *_ in SWITCHES:
            body = json.dumps({"ip": ip, "gwId": dev_id, "version": str(ver)}).encode()
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind((ip, 0))
            if ver == 3.5:
                m = mh.pack_message(TuyaMessage(0, 0x13, 0, body, 0, True, H.PREFIX_6699_VALUE, True), hmac_key=udpkey)
                s.sendto(m, ("127.0.0.1", 7000))
            else:
                m = mh.pack_message(TuyaMessage(0, 0x13, None, bytes(4) + ch.AESCipher(udpkey).encrypt(body, False), 0, True, H.PREFIX_55AA_VALUE, False))
                s.sendto(m, ("127.0.0.1", 6667))
            s.close()
        time.sleep(2)


if __name__ == "__main__":
    for sw in SWITCHES:
        threading.Thread(target=serve, args=sw, daemon=True).start()
    threading.Thread(target=announce, daemon=True).start()
    HTTPServer(("127.0.0.1", CLOUD), Cloud).serve_forever()
