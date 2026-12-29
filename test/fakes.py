"""Stand-ins for OpenRouter and GitHub, so the whole thing can run with no keys and no network.
The "model" first tries something plausible and wrong, then the fix we already know."""
import base64, json, os, re, sys, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WRONG = {   # patient: what a hasty surgeon would do
    "santa": ("char clean[24];", "char clean[64];"),                        # moves the overflow into the list itself
    "cocoa": ("if (ml < 0)", "if (ml < 0 || people < 0)"),                  # forgets zero
    "sleigh": ("int steps =", "if (!a) { say(\"No.\"); return; }\n    int steps ="),       # checks only one end
    "elves": ("char *name = malloc", "if (hour > 23) { say(\"No.\"); return; }\n    char *name = malloc"),   # forgets negative hours
    "cards": ("if (!end) {", "if (!end || 1) {"),                           # breaks every good card
    "lights": ("i += step) lit++;", "i += step ? step : 1) lit++;"),        # negative steps still hang
    "letters": ("strcpy(copy, text);", "strncpy(copy, text, (size_t)n);"),  # no terminator
    "gifts": ("free(old->what);", "/* free(old->what); */"),                # still reads old->swaps
}
pulls, files, log, left = [], {}, [], [50]


class Fake(BaseHTTPRequestHandler):
    log_message = lambda *a: None

    def out(self, j, code=200):
        b = json.dumps(j).encode()
        self.send_response(code)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def body(self):
        return json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"{}")

    def do_GET(self):
        if self.path.endswith("/key"):
            return self.out({"data": {"free_model_daily_requests": {"remaining": left[0]}}})
        if "/pulls" in self.path:
            head = re.search(r"head=[^:]+:(.+)", self.path)[1]
            return self.out([p for p in pulls if p["head"] == head])
        if "/git/ref/" in self.path:
            return self.out({"object": {"sha": "0" * 40}})
        p = re.search(r"/contents/(.+)\?", self.path)[1]
        with open(f"{ROOT}/{p}", "rb") as f:
            self.out({"content": base64.b64encode(f.read()).decode(), "sha": "1" * 40})

    def do_PUT(self):
        files[self.path] = self.body()
        self.out({})

    def do_POST(self):
        j = self.body()
        if "/repos/" in self.path:
            if self.path.endswith("/pulls"):
                pulls.append({"head": j["head"], "html_url": f"https://github.com/example/boltmedic/pull/{len(pulls) + 1}", "title": j["title"], "body": j["body"]})
                return self.out(pulls[-1], 201)
            return self.out({}, 201)
        text = j["messages"][1]["content"]
        who = re.search(r'"patient": "(\w+)"', text)[1]
        source = text.split("The source:\n", 1)[1]
        free = j["model"].endswith(":free")
        assert free == ("provider" in j) and (not free or j["provider"]["max_price"] == {"prompt": 0, "completion": 0})
        log.append(j["model"])
        tries = sum(m["role"] == "tool" for m in j["messages"])
        rx = f"{ROOT}/patients/rx/{who}.c"
        if tries == 0 and who in WRONG:
            args = {"label": "a hasty fix", "why": "It looked right.", "edits": [{"find": WRONG[who][0], "replace": WRONG[who][1]}]}
        elif os.path.exists(rx):
            with open(rx) as f:
                args = {"label": "check it before using it", "why": "The input was trusted.", "edits": [{"find": source, "replace": f.read()}]}
        elif "strcpy(copy, line);" in source:
            args = {"label": "copy only what fits", "why": "A long wish ran past the buffer.",
                    "edits": [{"find": "strcpy(copy, line);", "replace": "strncpy(copy, line, sizeof copy - 1);\n        copy[sizeof copy - 1] = 0;"}]}
        else:
            args = None
        fn = {"name": "try_fix", "arguments": json.dumps(args)} if args else {"name": "give_up", "arguments": '{"why": "no idea"}'}
        self.out({"choices": [{"message": {"role": "assistant", "content": "", "tool_calls": [{"id": f"c{tries}", "type": "function", "function": fn}]}}], "usage": {"cost": 0 if free else 0.0001}})


def serve(port):
    s = ThreadingHTTPServer(("127.0.0.1", port), Fake)
    s.daemon_threads = True
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s


if __name__ == "__main__":
    serve(int(sys.argv[1]))
    threading.Event().wait()
