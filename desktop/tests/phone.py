"""Plays the phone, with a different encryption library than the apps use. Needs: pip install cryptography

phone.py pair CODE       pairs with the text of a QR code, checks the rules, then draws a page
phone.py run LINE...     connects as the paired phone and sends lines; "sleep N" waits, "state KEY=VALUE" checks
"""
import base64, json, os, socket, struct, sys, time
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

PORT = int(os.environ.get("PHONEPEN_PORT", 45454))
HOST = os.environ.get("PHONEPEN_HOST", "127.0.0.1")
FILE = os.environ.get("PHONE_FILE", "phone.json")
b64 = lambda b: base64.b64encode(b).decode()
point = lambda k: k.public_key().public_bytes(Encoding.X962, PublicFormat.UncompressedPoint)
new_key = lambda: ec.generate_private_key(ec.SECP256R1())


class Phone:
    def __init__(self, key, computer=None, name="SM-S928B"):
        self.s = socket.create_connection((HOST, PORT), 5)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.f = self.s.makefile("rb")
        nonce = os.urandom(16)
        self.s.sendall(f"PP2 {b64(point(key))} {b64(nonce)} {b64(name.encode())}\n".encode())
        magic, pub, theirs, _ = self.f.readline().decode().split()
        assert magic == "PP2"
        self.computer = pub
        assert computer in (None, pub), "another computer"
        pub = base64.b64decode(pub)
        shared = key.exchange(ec.ECDH(), ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), pub))
        bits = HKDF(hashes.SHA256(), 64, nonce + base64.b64decode(theirs), b"phonepen" + point(key) + pub).derive(shared)
        self.out, self.into = AESGCM(bits[:32]), AESGCM(bits[32:])
        self.sent = self.received = 0
        self.state, self.icons = None, {}
        self.ink, self.piece, self.shown, self.pongs = [], b"", None, []

    def send(self, *lines):
        data = self.out.encrypt(struct.pack(">IQ", 0, self.sent), "\n".join(lines).encode(), None)
        self.sent += 1
        self.s.sendall(struct.pack(">H", len(data)) + data)

    def take(self, m):
        self.shown = None
        if m["ink"] == "cut": del self.ink[m["at"]:m["at"] + m["drop"]]
        elif m["ink"] == "show": self.shown = [len(s) // 12 for s in self.ink]
        else:
            self.piece += base64.b64decode(m["pts"])
            if not m["more"]: self.ink.insert(m["at"], self.piece); self.piece = b""

    def read(self, seconds=0.4):
        """Reads whatever arrives until it has been quiet for a while. False once the computer has hung up."""
        self.s.settimeout(seconds)
        end = time.time() + 2 * seconds  # the computer's signs of life come forever
        try:
            while time.time() < end:
                head = self.f.read(2)
                if len(head) < 2: return False
                data = self.into.decrypt(struct.pack(">IQ", 0, self.received), self.f.read(struct.unpack(">H", head)[0]), None)
                self.received += 1
                if not data: continue
                message = json.loads(data)
                if "pong" in message: self.pongs.append(message)
                elif "ink" in message: self.take(message)
                elif "icon" in message: self.icons[message["icon"]] = base64.b64decode(message["png"])
                else: self.state = message
            return True
        except TimeoutError:
            self.f = self.s.makefile("rb")  # a file that has timed out can't be read again
            return True


def save(key, computer):
    json.dump({"key": key.private_numbers().private_value, "computer": computer}, open(FILE, "w"))

def saved():
    d = json.load(open(FILE))
    return ec.derive_private_key(d["key"], ec.SECP256R1()), d["computer"]


def pair(code):
    magic, computer, secret, addresses = code.split("|")
    assert magic == "PHONEPEN1"
    for a in filter(None, addresses.split(",")): socket.inet_aton(a)

    stranger = Phone(new_key(), computer)
    stranger.send("c tool eraser")
    assert not stranger.read(3) and stranger.state == {"error": "unpaired"}, stranger.state
    guess = Phone(new_key(), computer)
    guess.send("k " + b64(os.urandom(16)))
    assert not guess.read(3) and guess.state == {"error": "unpaired"}

    key = new_key()
    me = Phone(key, computer)
    me.send("k " + secret, "s 2600 1200")
    assert me.read() and me.state["tool"] == "pen", me.state
    kinds = {"tool": str, "mode": str, "colors": list, "color": int, "size": int, "width": float, "undo": bool, "redo": bool,
             "prev": bool, "next": bool, "aspect": float, "targets": list, "target": str}
    assert {k: type(v) for k, v in me.state.items()} == kinds, me.state
    assert all(set(t) == {"id", "name", "app"} for t in me.state["targets"]) and not me.state["targets"][0]["app"]
    save(key, computer)

    again = Phone(new_key(), computer)  # the code only works once
    again.send("k " + secret)
    assert not again.read(3) and again.state == {"error": "unpaired"}

    twin = Phone(key, computer)  # the same phone reconnecting replaces its old connection
    twin.send("s 2600 1200")
    assert twin.read() and twin.state["tool"] == "pen" and not me.read(1)

    for junk in (b"GET / HTTP/1.1\r\n\r\n", b"x" * 600, b"PP2 a b c\n", b"\x00\n"):
        s = socket.create_connection((HOST, PORT), 5)
        s.settimeout(3)
        s.sendall(junk)
        try: assert s.recv(100) == b"", junk
        except ConnectionResetError: pass
    forged = Phone(key, computer)  # a changed frame ends the connection
    forged.s.sendall(struct.pack(">H", 20) + os.urandom(20))
    assert not forged.read(3)

    twin.send("s 2600 1200", "h 500 500")
    for _ in range(4):
        twin.send("")
        assert twin.read(1), "an idle connection stays open"
    page(twin)
    # A phone from before 1.2.0 takes anything it doesn't know for the state of the buttons, and stumbles.
    assert not twin.pongs and not twin.ink and twin.shown is None, "sent something an old phone can't read"

    crowd = [socket.create_connection((HOST, PORT), 5) for _ in range(20)]  # strangers can't keep the real phone out
    new = Phone(key, computer)
    new.send("s 2600 1200", "i", "p 7 12", "v 0", "c show on")  # only the Mac app can show the screen: the last two do nothing here
    assert new.read() and len(new.shown) == 5 and new.pongs == [{"pong": 7}], (new.shown, new.pongs)
    stroke(new, [(500 + i % 900, 900) for i in range(7000)], pace=0)  # more than fits in one frame
    assert new.read(1) and new.shown[-1] == 7000, new.shown
    new.send("c undo")
    assert new.read() and len(new.shown) == 5
    new.send("c rgb 12AB9F"); new.read(); assert new.state["colors"][new.state["color"]] == "12AB9F", new.state
    new.send("c color 3", "c mode mouse"); new.read(); assert new.shown == []
    new.send("c mode page"); new.read(); assert len(new.shown) == 5
    new.send("c delete another-page"); new.read(); assert len(new.shown) == 5
    seen = len(new.pongs)
    new.send(*["i"] * 20000, "p 8 12")  # asking again and again gets nothing more
    size = new.received
    assert new.read(1) and len(new.pongs) == seen + 1 and new.received - size < 10, new.received - size
    print("phone ok")


def stroke(p, points, pressure=lambda t: 0.5, button=0, pace=0.002):
    points = list(points)
    for i, (x, y) in enumerate(points):
        f = pressure(i / max(len(points) - 1, 1))
        p.send(f"d {x:.1f} {y:.1f} {f:.3f} {button}" if i == 0 else f"m {x:.1f} {y:.1f} {f:.3f}")
        time.sleep(pace)
    p.send("u")


def page(p):
    from math import pi, sin
    wave = lambda x, y, w, h: [(x + w * t / 80, y + h * sin(t / 80 * 4 * pi)) for t in range(81)]
    stroke(p, wave(300, 300, 1400, 110), lambda t: abs(sin(t * 6)))
    for i in range(1, 4):
        p.send(f"c color {i}", f"c size {2 + i * 2}")
        stroke(p, wave(300, 300 + i * 200, 1400, 70), lambda t: t)
    p.send("c tool highlighter", "c size 5")
    stroke(p, [(280 + t * 15, 320) for t in range(100)])
    p.send("c tool pen", "c size 3", "h 2000 600")
    assert p.read() and p.state["undo"]


def run(lines):
    key, computer = saved()
    p = Phone(key, computer)
    p.send("s 2600 1200")
    p.read()
    for line in lines:
        word, _, rest = line.partition(" ")
        if word == "sleep":
            end = time.time() + float(rest)
            while time.time() < end:
                p.send("")  # a phone without news still shows it's there
                p.read(min(0.5, float(rest) / 2)) or sys.exit("hung up")
        elif word == "page": page(p)
        elif word == "print": p.read(); print(json.dumps(p.state)); print({k: len(v) for k, v in p.icons.items()})
        elif word == "app": p.read(); p.send(f"c mode {rest.split()[0]} " + next(t["id"] for t in p.state["targets"] if rest.split(None, 1)[1] in t["name"]))
        elif word == "wave": x, y, w, h = map(float, rest.split()); stroke(p, [(x + w * t / 60, y + h * (t % 20) / 20) for t in range(61)])
        elif word == "state":
            p.read()
            k, v = rest.split("=")
            assert json.dumps(p.state[k]).strip('"') == v, (rest, p.state)
        elif word == "vanish": p.s.close(); return
        else: p.send(line)
    p.read(0.2)


if __name__ == "__main__":
    pair(sys.argv[2]) if sys.argv[1] == "pair" else run(sys.argv[2:])
