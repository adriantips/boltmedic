#!/usr/bin/env python3
"""Twelve bugs, one real model. Run it against a ward whose surgeon has MODELS set to one model:

  exam.py http://127.0.0.1:18080 [NAME...]
"""
import json, sys, time, urllib.error, urllib.request, os

HERE = os.path.dirname(os.path.abspath(__file__))
URL = sys.argv[1].rstrip("/")
BUGS = [("santa", "ADD Bartholomew-Maximilian-Fitzgerald-von-Christmas-the-Third nice"), ("cocoa", "POUR 900 0"), ("sleigh", "ROUTE Oslo Atlantis"),
        ("elves", "ASSIGN 90000000 Pip"), ("cards", "LOOP"), ("lights", "EVERY 0 24"), ("gifts", "SWAP 0 a-pony"),
        ("letters", "SEND 4 I have been good all year and I can prove it, ask my sister"),
        ("parens", "SUM " + "(" * 990), ("ring", "WHO 3"), ("table", "FARM 40 20"), ("tokens", "SWAP hello")]
GOOD = {"parens": ["SUM (1(2 3)4)"], "ring": ["SEEN Ada", "WHO 1"], "table": [], "tokens": ["SWAP one two"]}


def post(path, body=b""):
    try:
        r = urllib.request.urlopen(urllib.request.Request(URL + path, data=body if isinstance(body, bytes) else body.encode(), method="POST"), timeout=120)
    except urllib.error.HTTPError as e:
        r = e
    return r.status, r.read().decode().strip(), r.headers.get("X-BoltMedic") or ""


BUGS = [b for b in BUGS if b[0] in sys.argv[2:] or not sys.argv[2:]]
score = 0
for who, lethal in BUGS:
    m = json.loads(post("/start")[1])["machine"]
    time.sleep(6)
    if who in GOOD:
        with open(f"{HERE}/exam/{who}.c") as f:
            code, text, _ = post(f"/admit/{m}", json.dumps({"name": who, "source": f.read()}))
        assert code == 200, text
        for g in GOOD[who]:
            assert post(f"/ask/{m}/{who}", g)[0] == 200
    t = time.time()
    code, text, how = post(f"/ask/{m}/{who}", lethal)
    ok = "surgeon" in how
    score += ok
    print(f"{'healed' if ok else 'NOT   '} {who:8} {time.time() - t:5.1f} s  {how or text[:60]!r}  -> {text[:50]!r}", flush=True)
print(f"{score} of {len(BUGS)}")
