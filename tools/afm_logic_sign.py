#!/usr/bin/env python3
"""Sign and check BlueV8 AFM simulation logic packages (issue #4).

A package is one JSON file the app downloads with "Update AFM Logic":

    {"format": "bluev8-afm-logic/1", "version": "1.0.0", "key": "<key id>",
     "sha256": "<hex of the UTF-8 script>", "signature": "<base64 Ed25519>",
     "script": "<JavaScript>"}

The signature covers  format \\n key \\n version \\n sha256 \\n  (UTF-8). The app
accepts it only when the key id names a trusted public key in that app.

Ed25519 is the RFC 8032 reference algorithm in plain Python (no third-party
package), so it is slow but needs nothing beyond the standard library.

    python tools/afm_logic_sign.py keygen  --out <secret-key-file>
    python tools/afm_logic_sign.py sign    --key <secret-key-file> --key-id <id>
                                           --version 1.0.0 --script logic.js --out afm-logic.json
    python tools/afm_logic_sign.py verify  --package afm-logic.json --public <hex> --key-id <id>
    python tools/afm_logic_sign.py selftest

Keep the secret key file out of every repository.
"""
import argparse
import base64
import hashlib
import json
import os
import re
import sys

FORMAT = "bluev8-afm-logic/1"
VERSION_RE = re.compile(r"^[0-9]{1,9}(\.[0-9]{1,9}){0,3}$")
KEY_ID_RE = re.compile(r"^[A-Za-z0-9._-]{1,64}$")

# ---- RFC 8032 section 6 reference Ed25519 ----------------------------------
_p = 2 ** 255 - 19
_q = 2 ** 252 + 27742317777372353535851937790883648493
_d = -121665 * pow(121666, _p - 2, _p) % _p
_I = pow(2, (_p - 1) // 4, _p)


def _sha512(m):
    return hashlib.sha512(m).digest()


def _add(P, Q):
    A, B = (P[1] - P[0]) * (Q[1] - Q[0]) % _p, (P[1] + P[0]) * (Q[1] + Q[0]) % _p
    C, D = 2 * P[3] * Q[3] * _d % _p, 2 * P[2] * Q[2] % _p
    E, F, G, H = B - A, D - C, D + C, B + A
    return (E * F % _p, G * H % _p, F * G % _p, E * H % _p)


def _mul(s, P):
    Q = (0, 1, 1, 0)
    while s > 0:
        if s & 1:
            Q = _add(Q, P)
        P = _add(P, P)
        s >>= 1
    return Q


def _equal(P, Q):
    return (P[0] * Q[2] - Q[0] * P[2]) % _p == 0 and (P[1] * Q[2] - Q[1] * P[2]) % _p == 0


def _recover_x(y, sign):
    if y >= _p:
        return None
    x2 = (y * y - 1) * pow(_d * y * y + 1, _p - 2, _p)
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (_p + 3) // 8, _p)
    if (x * x - x2) % _p != 0:
        x = x * _I % _p
    if (x * x - x2) % _p != 0:
        return None
    if (x & 1) != sign:
        x = _p - x
    return x


_gy = 4 * pow(5, _p - 2, _p) % _p
_gx = _recover_x(_gy, 0)
_G = (_gx, _gy, 1, _gx * _gy % _p)


def _compress(P):
    zinv = pow(P[2], _p - 2, _p)
    x, y = P[0] * zinv % _p, P[1] * zinv % _p
    return int.to_bytes(y | ((x & 1) << 255), 32, "little")


def _decompress(s):
    if len(s) != 32:
        return None
    y = int.from_bytes(s, "little")
    sign = y >> 255
    y &= (1 << 255) - 1
    x = _recover_x(y, sign)
    return None if x is None else (x, y, 1, x * y % _p)


def _expand(secret):
    if len(secret) != 32:
        raise ValueError("Ed25519 seed must be 32 bytes")
    h = _sha512(secret)
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    return a, h[32:]


def public_key(seed):
    a, _ = _expand(seed)
    return _compress(_mul(a, _G))


def sign(seed, msg):
    a, prefix = _expand(seed)
    A = _compress(_mul(a, _G))
    r = int.from_bytes(_sha512(prefix + msg), "little") % _q
    Rs = _compress(_mul(r, _G))
    h = int.from_bytes(_sha512(Rs + A + msg), "little") % _q
    s = (r + h * a) % _q
    return Rs + int.to_bytes(s, 32, "little")


def verify(public, msg, signature):
    if len(public) != 32 or len(signature) != 64:
        return False
    A = _decompress(public)
    R = _decompress(signature[:32])
    if A is None or R is None:
        return False
    s = int.from_bytes(signature[32:], "little")
    if s >= _q:
        return False
    h = int.from_bytes(_sha512(signature[:32] + public + msg), "little") % _q
    return _equal(_mul(s, _G), _add(R, _mul(h, A)))


# ---- package format --------------------------------------------------------
def signed_message(key_id, version, sha256_hex):
    return "\n".join([FORMAT, key_id, version, sha256_hex, ""]).encode("utf-8")


def make_package(seed, key_id, version, script):
    if not VERSION_RE.match(version):
        raise ValueError("version must be 1-4 dot-separated numbers, e.g. 1.0.0")
    if not KEY_ID_RE.match(key_id):
        raise ValueError("key id: 1-64 characters from A-Z a-z 0-9 . _ -")
    digest = hashlib.sha256(script.encode("utf-8")).hexdigest()
    sig = sign(seed, signed_message(key_id, version, digest))
    return {"format": FORMAT, "version": version, "key": key_id, "sha256": digest,
            "signature": base64.b64encode(sig).decode("ascii"), "script": script}


def check_package(package, key_id, public):
    if package.get("format") != FORMAT:
        return "unknown format"
    if package.get("key") != key_id:
        return "signed with another key"
    script = package.get("script")
    if not isinstance(script, str) or not script:
        return "no script"
    digest = hashlib.sha256(script.encode("utf-8")).hexdigest()
    if package.get("sha256") != digest:
        return "integrity check failed (sha256)"
    try:
        sig = base64.b64decode(package.get("signature", ""), validate=True)
    except ValueError:
        return "signature is not base64"
    if not verify(public, signed_message(key_id, package.get("version", ""), digest), sig):
        return "authenticity check failed (signature)"
    return ""


def _selftest():
    # RFC 8032 section 7.1, TEST 1 and TEST 2.
    vectors = [
        ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
         "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
         "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
        ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
         "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
         "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
    ]
    for seed, pub, msg, sig in vectors:
        seed, pub, msg, sig = (bytes.fromhex(v) for v in (seed, pub, msg, sig))
        assert public_key(seed) == pub, "public key"
        assert sign(seed, msg) == sig, "signature"
        assert verify(pub, msg, sig), "verify"
        assert not verify(pub, msg + b"x", sig), "verify rejects a changed message"
    print("selftest: RFC 8032 TEST 1 and TEST 2 PASS")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    k = sub.add_parser("keygen")
    k.add_argument("--out", required=True)
    s = sub.add_parser("sign")
    s.add_argument("--key", required=True)
    s.add_argument("--key-id", required=True)
    s.add_argument("--version", required=True)
    s.add_argument("--script", required=True)
    s.add_argument("--out", required=True)
    v = sub.add_parser("verify")
    v.add_argument("--package", required=True)
    v.add_argument("--public", required=True)
    v.add_argument("--key-id", required=True)
    sub.add_parser("selftest")
    a = ap.parse_args()

    if a.cmd == "selftest":
        _selftest()
    elif a.cmd == "keygen":
        if os.path.exists(a.out):
            sys.exit("refusing to overwrite " + a.out)
        seed = os.urandom(32)
        fd = os.open(a.out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w") as f:
            f.write(seed.hex() + "\n")
        print("public key (hex, 32 bytes):", public_key(seed).hex())
    elif a.cmd == "sign":
        with open(a.key) as f:
            seed = bytes.fromhex(f.read().strip())
        with open(a.script, encoding="utf-8") as f:
            script = f.read()
        package = make_package(seed, a.key_id, a.version, script)
        with open(a.out, "w", encoding="utf-8", newline="\n") as f:
            json.dump(package, f, ensure_ascii=False, indent=1)
            f.write("\n")
        print("signed", a.out, "version", a.version, "sha256", package["sha256"])
    elif a.cmd == "verify":
        with open(a.package, encoding="utf-8") as f:
            package = json.load(f)
        problem = check_package(package, a.key_id, bytes.fromhex(a.public))
        if problem:
            sys.exit("REJECTED: " + problem)
        print("OK", package["version"], package["sha256"])


if __name__ == "__main__":
    main()
