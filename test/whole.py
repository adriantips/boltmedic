#!/usr/bin/env python3
"""Everything at once, on this machine: ward, surgeon, and stand-ins for the model and GitHub.
With "play" it stays up, on http://127.0.0.1:18080"""
import json, os, subprocess, sys, tempfile, threading, time, urllib.error, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT + "/test")
sys.path.insert(0, ROOT + "/patients")
import fakes

LETHAL = {
    "santa": "ADD Bartholomew-Maximilian-Fitzgerald-von-Christmas-the-Third nice", "cocoa": "POUR 900 0", "sleigh": "ROUTE Oslo Atlantis",
    "elves": "ASSIGN 90000000 Pip", "cards": "LOOP", "lights": "EVERY 0 24", "gifts": "SWAP 0 a-pony",
    "letters": "SEND 4 I have been good all year and I can prove it, ask my sister",
}
bad = 0


def check(what, ok, got=""):
    global bad
    bad += not ok
    print(("ok   " if ok else "FAIL ") + what, "" if ok else got, flush=True)


def post(path, body=b"", timeout=110):
    try:
        with urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:18080" + path, data=body if isinstance(body, bytes) else body.encode(), method="POST"), timeout=timeout) as r:
            return r.status, r.read().decode().strip()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode().strip()


state = tempfile.mkdtemp()
env = {**os.environ, "PORT": "18080", "THEATRE_PORT": "18081", "BELL": "http://127.0.0.1:18082/", "PHARMACY": "0", "WARD": "http://127.0.0.1:18081",
       "BELL_PORT": "18082", "MODEL_URL": "http://127.0.0.1:18083/v1", "GITHUB_URL": "http://127.0.0.1:18083", "REPO": "example/boltmedic", "STATE": state, "PAID": "1", "DAILY_DOLLARS": "0.0009"}
fakes.serve(18083)
out = open(state + "/log", "w")
ps = [subprocess.Popen([sys.executable, f"{ROOT}/{p}"], env=env, stdout=out, stderr=out) for p in ("brain/agent.py", "ward/gateway.py")]
try:
    for _ in range(100):
        try:
            urllib.request.urlopen("http://127.0.0.1:18080/health").read()
            break
        except OSError:
            time.sleep(0.1)
    if "play" in sys.argv:
        print("http://127.0.0.1:18080", flush=True)
        threading.Event().wait()
    m = json.loads(post("/start")[1])["machine"]
    threading.Thread(target=lambda: urllib.request.urlopen(f"http://127.0.0.1:18080/screen/{m}").read(), daemon=True).start()
    time.sleep(6)
    check("a good request", post(f"/ask/{m}/santa", "ADD Zoe nice") == (200, "Zoe is on the nice list."))
    for who, req in LETHAL.items():
        t = time.time()
        code, text = post(f"/ask/{m}/{who}", req)
        check(f"{who}: killed, healed, answered in {time.time() - t:.1f} s: {text[:60]}", code == 200 and text != "", (code, text))
        t = time.time()
        code, text = post(f"/ask/{m}/{who}", req)
        check(f"{who}: the same request can't hurt it now", code == 200 and time.time() - t < 3, (code, text))
    check("santa still remembers Zoe", post(f"/ask/{m}/santa", "CHECK Zoe") == (200, "Zoe has been nice."))
    check("one pull request per bug", len(fakes.pulls) == 8, [p["head"] for p in fakes.pulls])

    src = '#include "bolt.h"\nstatic char last[32];\nvoid request(char *line) {\n    char copy[32];\n    strcpy(copy, line);\n    strcpy(last, copy);\n    say("Noted %s", last);\n}\n'
    code, text = post(f"/admit/{m}", json.dumps({"name": "wishes", "source": src}))
    check("a visitor's program gets a bed", code == 200, text)
    post(f"/ask/{m}/wishes", "a train")
    code, text = post(f"/ask/{m}/wishes", "a train that goes all the way around the house and back")
    check(f"and gets healed too: {text}", code == 200 and text.startswith("Noted a train that"), (code, text))
    check("but no pull request", len(fakes.pulls) == 8)
    for name, evil in {"reads our files": '#include "/etc/passwd"', "hides it": '#inc\\\nlude "/etc/passwd"', "digraph": '%:include "/etc/passwd"', "macro include": '#define X "/etc/passwd"\n#include X',
                       "comment in between": '# /* hi */ include "/etc/passwd"', "comment after a string": 'char *a = "/*";\n#include "/etc/passwd"\nchar *b = "*/";',
                       "pasted assembly": '#define C(a,b) a##b\nvoid f(void) { C(__as,m__)("hlt"); }', "a strange name": '#define C(a,b) a##b\nint x C(__as,m__)("a } INCLUDE /etc/passwd") = 1;',
                       "a strange section": '__attribute__((section(".text.x) } INCLUDE /etc/passwd"))) void f(void) { }', "a huge program": 'char x[1 << 30] = { 1 };',
                       "assembly": 'void request(char *l) { __asm__("hlt"); }', "incbin": '__asm__(".incbin \\"/etc/passwd\\"");'}.items():
        code, text = post(f"/admit/{m}", json.dumps({"name": "evil", "source": '#include "bolt.h"\n' + evil + "\nvoid request(char *l) { say(l); }\n"}))
        check(f"refused: {name}", code == 400, text)
    paid = [":free" not in m for m in fakes.log]
    check("a better model while the cents last, then the free ones", paid == [True] * 9 + [False] * (len(paid) - 9) and len(paid) > 9, fakes.log)
    fakes.left[0], asked = 0, len(fakes.log)            # the free calls are gone for today
    time.sleep(31)
    n = json.loads(post("/start")[1])["machine"]
    threading.Thread(target=lambda: urllib.request.urlopen(f"http://127.0.0.1:18080/screen/{n}").read(), daemon=True).start()
    time.sleep(6)
    t = time.time()
    code, text = post(f"/ask/{n}/santa", LETHAL["santa"])
    check(f"no free calls left, healed from its notes in {time.time() - t:.1f} s: {text[:60]}", code == 200 and text != "" and time.time() - t < 10 and len(fakes.log) == asked, (code, text))
    post(f"/admit/{n}", json.dumps({"name": "wishes", "source": src}))
    code, text = post(f"/ask/{n}/wishes", "a train that goes all the way around the house and back")
    check(f"and it remembers a visitor's program: {text}", code == 200 and text.startswith("Noted a train that") and len(fakes.log) == asked, (code, text))
    check("still one pull request per bug", len(fakes.pulls) == 8)
    check("health", json.loads(urllib.request.urlopen("http://127.0.0.1:18080/health").read())["surgeon"])
finally:
    for p in ps:
        p.terminate()
    out.close()
    if bad or "-v" in sys.argv:
        print(open(state + "/log").read()[-5000:])
        if fakes.pulls:
            print(fakes.pulls[0]["body"])
print("all good" if not bad else f"{bad} failed")
sys.exit(bool(bad))
