"""What the surgeon may do. The model never sees this file and can't talk its way
around it: every number here is checked by plain code.

Whether a fix goes live isn't decided here either. That's the medic's trials.
"""
import difflib, hashlib, json, os, re, threading, time

TRIES = 5                   # fixes per case
TURNS = 14                  # model calls per case
SECONDS = 75                # the medic closes a case after 90
DAILY_DOLLARS = float(os.environ.get("DAILY_DOLLARS", "1.00"))
RESERVE = int(os.environ.get("RESERVE", "25"))                # with fewer free calls than this left today, our own patients get a fix from the notes
PR_LINES = 40               # a bigger diff than this gets no pull request
STATE = os.environ.get("STATE", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "state"))

_lock = threading.Lock()


def _load(name):
    try:
        with open(f"{STATE}/{name}.json") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def _save(name, value):
    os.makedirs(STATE, exist_ok=True)
    with open(f"{STATE}/{name}.tmp", "w") as f:
        json.dump(value, f)
    os.replace(f"{STATE}/{name}.tmp", f"{STATE}/{name}.json")


def spend(dollars):
    with _lock:
        b, day = _load("budget"), time.strftime("%Y-%m-%d", time.gmtime())
        _save("budget", {day: b.get(day, 0) + dollars})


def open_for_business():
    return _load("budget").get(time.strftime("%Y-%m-%d", time.gmtime()), 0) < DAILY_DOLLARS


def affordable(model):
    """This runs on free models only, unless somebody says PAID=1 out loud."""
    return model.endswith(":free") or model == "openrouter/free" or os.environ.get("PAID") == "1"


def note_key(chart, source):
    return slug(chart) + "-" + hashlib.sha256(source.encode()).hexdigest()[:12]


def note(chart, source):
    """A fix of its own that already survived the trials once, for exactly this bug in exactly this source."""
    return _load("notes").get(note_key(chart, source))


def remember(chart, source, new, label, why):
    with _lock:
        n, key = _load("notes"), note_key(chart, source)
        if key not in n and (chart.get("builtin") or len(n) < 300 and len(new) < 8000):     # the first one stays
            n[key] = {"source": new, "label": label, "why": why}
            _save("notes", n)


def plain(text, most):
    """Model text on its way to somebody's screen or a pull request."""
    text = re.sub(r"\s+", " ", re.sub(r"[^ -~\n]", "", str(text))).strip()
    return text[:most]


def apply_edits(source, edits):
    if not isinstance(edits, list) or not edits or len(edits) > 12:
        raise ValueError("edits must be a list of 1 to 12 {find, replace}")
    for i, e in enumerate(edits, 1):
        find, new = str(e["find"]), str(e["replace"])
        n = source.count(find) if find else 0
        if n != 1:
            raise ValueError(f"edit {i}: the text to find appears {n} times in the current source. It has to appear exactly once, whitespace included")
        source = source.replace(find, new)
    if len(source) > 32768:
        raise ValueError("the file got too long")
    return source


def diff(old, new, path):
    return "".join(difflib.unified_diff(old.splitlines(True), new.splitlines(True), "a/" + path, "b/" + path))


def slug(chart):
    """One bug, one branch: patient, function and what went wrong."""
    where = next((f["in"].split("+")[0] for f in chart["raw_frames"] if not f["in"].startswith(("_", "die", "check", "gate", "say", "vformat", "emit", "str", "mem", "free", "malloc", "?"))), "request")
    return re.sub(r"[^a-z0-9]+", "-", f"{chart['patient']}-{where}-{chart['fault']}".lower()).strip("-")[:70]


def may_open_pull_request(chart, verdict, text):
    """Ours, proven, and small enough to read. Never for code a visitor brought."""
    changed = [l for l in text.splitlines() if l[:1] in "+-" and l[:3] not in ("+++", "---")]
    return bool(chart.get("builtin") and verdict.get("ok") and verdict.get("source") == 1 and 0 < len(changed) <= PR_LINES)


def pull_requests():
    return _load("pulls")


def remember_pull_request(key, url):
    with _lock:
        p = _load("pulls")
        p[key] = url
        _save("pulls", p)


def pull_request_text(chart, verdict, why, tries):
    fence = lambda s: "```\n" + s.replace("```", "'''") + "\n```"
    return f"""`{chart['patient']}` {chart['fault']} while it was running. It's already patched and never stopped; this puts the same fix in the source.

**The request that did it**

{fence(plain(chart['request'], 600))}

**Where**

{fence(chr(10).join(plain(f, 100) for f in chart['frames'][:8]))}

**The fix**, in the surgeon's words

{fence(plain(why, 400))}

**What it had to survive** (attempt {tries})

- the deadly request, which now gets an answer
- {verdict['good']} earlier requests, each answered exactly as before
- {verdict['mutants']} broken variations of the deadly request, no crashes. The old code was asked {verdict['compared']} of the same things and could answer; {verdict['changed']} answers differ
- the living program, right before it went in

From the crash to the patch: {verdict['ms'] / 1000:.1f} s.
"""
