#!/bin/sh
# Host tests for dashboard-fetch (ICS parsing, recurrence rules, exclusions,
# overrides, time zones and the atomic cache) and dashboard-server.py (token
# auth, GET /kindle, POST /action/<id>, errors and timeout handling).
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
PY=${PYTHON:-python3}
exec "$PY" - "$ROOT" <<'PY'
import datetime as dt
import importlib.util
import json
import os
import pathlib
import stat
import sys
import tempfile
import threading
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer
from importlib.machinery import SourceFileLoader

sys.dont_write_bytecode = True
ROOT = pathlib.Path(sys.argv[1])
UTC = dt.timezone.utc


def load(name, path):
    loader = SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


def check_condition(cond, msg):
    if not cond:
        raise AssertionError(msg)


df = load("dashboard_fetch", ROOT / "src/rootfs/usr/local/bin/dashboard-fetch")
ds = load("dashboard_server", ROOT / "tools/dashboard-server.py")
df.LOCAL = UTC

# ---- dashboard-fetch: config, dates, durations -----------------------------
with tempfile.TemporaryDirectory() as td:
    conf_path = pathlib.Path(td) / "dashboard.conf"
    conf_path.write_text("# comment\nplace = Desk\nics = http://cal/a\nics=http://cal/b\nrefresh_minutes = 15\n")
    conf = df.read_conf(conf_path)
    check_condition(conf["place"] == "Desk", conf)
    check_condition(conf["ics"] == ["http://cal/a", "http://cal/b"], conf)
    check_condition(conf["refresh_minutes"] == "15", conf)

df.LOCAL = dt.timezone(dt.timedelta(hours=2))
d, allday = df.parse_dt("20261219T100000", {})
check_condition(d.utcoffset() == dt.timedelta(hours=2) and not allday, d)
d, allday = df.parse_dt("20261219", {"VALUE": "DATE"})
check_condition(d.hour == 0 and d.minute == 0 and allday, d)
d, _ = df.parse_dt("20261219T100000Z", {})
check_condition(d.tzinfo == UTC, d)
old_zi = df.ZoneInfo
df.ZoneInfo = lambda name: dt.timezone(dt.timedelta(hours=5)) if name == "Test/Zone" else old_zi(name)
d, _ = df.parse_dt("20261219T100000", {"TZID": '"Test/Zone"'})
check_condition(d.utcoffset() == dt.timedelta(hours=5), d)
df.ZoneInfo = old_zi
df.LOCAL = UTC
check_condition(df.parse_duration("PT1H30M") == dt.timedelta(hours=1, minutes=30), "duration")
check_condition(df.parse_duration("P1DT2H") == dt.timedelta(days=1, hours=2), "duration")
check_condition(df.parse_duration("nope") is None, "bad duration")
check_condition(df.parse_duration("-P1D") == dt.timedelta(days=-1), "negative duration")

# ---- dashboard-fetch: RRULE daily, weekly, monthly -------------------------
start = dt.datetime(2026, 1, 5, 10, 0, tzinfo=UTC)  # Monday
occ = list(df.occurrences(start, "FREQ=DAILY;COUNT=3", start + dt.timedelta(days=10)))
check_condition([x.day for x in occ] == [5, 6, 7], occ)
occ = list(df.occurrences(start, "FREQ=WEEKLY;BYDAY=MO,WE;COUNT=4", start + dt.timedelta(days=30)))
check_condition([x.day for x in occ] == [5, 7, 12, 14], occ)
mstart = dt.datetime(2026, 1, 13, 9, 0, tzinfo=UTC)  # second Tuesday
occ = list(df.occurrences(mstart, "FREQ=MONTHLY;BYDAY=2TU;COUNT=3", mstart + dt.timedelta(days=120)))
check_condition([(x.year, x.month, x.day) for x in occ] == [(2026, 1, 13), (2026, 2, 10), (2026, 3, 10)], occ)
m31 = dt.datetime(2026, 1, 31, 9, 0, tzinfo=UTC)
occ = list(df.occurrences(m31, "FREQ=MONTHLY;BYMONTHDAY=31;COUNT=3", dt.datetime(2026, 6, 1, tzinfo=UTC)))
check_condition([(x.month, x.day) for x in occ] == [(1, 31), (3, 31), (5, 31)], occ)
# UNTIL stops recurrence.
occ = list(df.occurrences(start, "FREQ=DAILY;UNTIL=20260107T100000Z", start + dt.timedelta(days=10)))
check_condition([x.day for x in occ] == [5, 6, 7], occ)


def calendar_events(ics, now, days="14"):
    df.get = lambda url, headers=None, data=None: ics.encode()
    out, errors = [], []
    df.calendars({"ics": ["http://calendar"], "days": days}, out, now, errors)
    check_condition(not errors, errors)
    return out


# ---- dashboard-fetch: EXDATE and RECURRENCE-ID override --------------------
daily_ics = """BEGIN:VCALENDAR
BEGIN:VEVENT
UID:daily
DTSTART:20260105T100000Z
DTEND:20260105T110000Z
SUMMARY:Daily standup
RRULE:FREQ=DAILY;COUNT=4
EXDATE:20260106T100000Z
END:VEVENT
END:VCALENDAR
"""
out = calendar_events(daily_ics, dt.datetime(2026, 1, 5, 0, 0, tzinfo=UTC))
check_condition(len(out) == 3, out)
check_condition([row[4] for row in out] == ["Daily standup"] * 3, out)
starts = [int(row[1]) for row in out]
check_condition(dt.datetime(2026, 1, 6, 10, 0, tzinfo=UTC).timestamp() not in starts, starts)

override_ics = """BEGIN:VCALENDAR
BEGIN:VEVENT
UID:series
DTSTART:20260105T090000Z
DTEND:20260105T100000Z
SUMMARY:Master
RRULE:FREQ=DAILY;COUNT=3
END:VEVENT
BEGIN:VEVENT
UID:series
RECURRENCE-ID:20260106T090000Z
DTSTART:20260106T120000Z
DTEND:20260106T130000Z
SUMMARY:Moved
END:VEVENT
END:VCALENDAR
"""
out = calendar_events(override_ics, dt.datetime(2026, 1, 5, 0, 0, tzinfo=UTC))
check_condition([(row[4], int(row[1])) for row in out] == [
    ("Master", int(dt.datetime(2026, 1, 5, 9, 0, tzinfo=UTC).timestamp())),
    ("Moved", int(dt.datetime(2026, 1, 6, 12, 0, tzinfo=UTC).timestamp())),
    ("Master", int(dt.datetime(2026, 1, 7, 9, 0, tzinfo=UTC).timestamp())),
], out)

# ---- dashboard-fetch: time zones in calendar events ------------------------
old_zi = df.ZoneInfo
df.ZoneInfo = lambda name: dt.timezone(dt.timedelta(hours=5)) if name == "Test/Zone" else old_zi(name)
tz_ics = """BEGIN:VCALENDAR
BEGIN:VEVENT
UID:tz
DTSTART;TZID="Test/Zone":20260105T150000
DTEND;TZID="Test/Zone":20260105T160000
SUMMARY:Tea
END:VEVENT
END:VCALENDAR
"""
out = calendar_events(tz_ics, dt.datetime(2026, 1, 5, 0, 0, tzinfo=UTC))
check_condition(len(out) == 1 and int(out[0][1]) == int(dt.datetime(2026, 1, 5, 10, 0, tzinfo=UTC).timestamp()), out)
df.ZoneInfo = old_zi

# ---- dashboard-fetch: atomic cache write -----------------------------------
with tempfile.TemporaryDirectory() as td:
    cache = pathlib.Path(td) / "dashboard.cache"
    df.CACHE = str(cache)
    df.LOCK = str(pathlib.Path(td) / "dashboard.lock")
    cache.write_text("old\n")
    df.fetch({"place": "Desk", "ics": []})
    text = cache.read_text()
    check_condition(text.startswith("updated\t") and "place\tDesk\n" in text, text)
    check_condition(not pathlib.Path(str(cache) + ".new").exists(), "temporary cache file left behind")

# ---- dashboard-server.py: token file and auth ------------------------------
with tempfile.TemporaryDirectory() as td:
    ds.TOKEN_FILE = pathlib.Path(td) / "config" / "dashboard-token"
    os.environ.pop("INKWELL_TOKEN", None)
    token = ds.load_token()
    check_condition(len(token) >= 20, token)
    check_condition(ds.TOKEN_FILE.read_text().strip() == token, "token not saved")
    check_condition(stat.S_IMODE(ds.TOKEN_FILE.stat().st_mode) == 0o600, "token file mode")
    os.environ["INKWELL_TOKEN"] = "from-env"
    check_condition(ds.load_token() == "from-env", "env token")
    os.environ.pop("INKWELL_TOKEN", None)

real_run = ds.subprocess.run


def fake_run(cmd, **kwargs):
    if "slow-marker" in cmd:
        raise ds.subprocess.TimeoutExpired(cmd, 30)
    return real_run(cmd, **kwargs)


ds.subprocess.run = fake_run
ds.ACTIONS = {
    "echo": {"label": "Echo", "cmd": ["sh", "-c", "printf 'hello\\nworld'"]},
    "fail": {"label": "Fail", "cmd": ["sh", "-c", "printf 'oops\\n' >&2; exit 2"]},
    "missing": {"label": "Missing", "cmd": ["inkwell-no-such-command"]},
    "slow": {"label": "Slow", "cmd": ["slow-marker"]},
}
ds.Handler.token = "secret"
ds.Handler.log_message = lambda *a, **k: None
srv = ThreadingHTTPServer(("127.0.0.1", 0), ds.Handler)
port = srv.server_address[1]
th = threading.Thread(target=srv.serve_forever, daemon=True)
th.start()


def request(method, path, token=None):
    data = b"" if method == "POST" else None
    headers = {} if token is None else {"X-Inkwell-Token": token}
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, method=method, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            return resp.status, json.loads(resp.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


try:
    check_condition(request("GET", "/kindle")[0] == 403, "missing token must be 403")
    check_condition(request("GET", "/kindle", "wrong")[0] == 403, "wrong token must be 403")
    code, body = request("GET", "/kindle", "secret")
    check_condition(code == 200, (code, body))
    check_condition([b["id"] for b in body["buttons"]] == ["echo", "fail", "missing", "slow"], body)
    check_condition("title" in body and isinstance(body["lines"], list), body)
    check_condition(request("GET", "/else", "secret")[0] == 404, "unknown GET path")
    check_condition(request("POST", "/action/echo", "wrong")[0] == 403, "action wrong token")
    check_condition(request("POST", "/action/nope", "secret")[0] == 404, "unknown action")
    check_condition(request("POST", "/other", "secret")[0] == 404, "unknown POST path")
    code, body = request("POST", "/action/echo", "secret")
    check_condition(code == 200 and body == {"ok": True, "message": "hello"}, (code, body))
    code, body = request("POST", "/action/fail", "secret")
    check_condition(code == 200 and body["ok"] is False and body["message"] == "Failed: oops", (code, body))
    code, body = request("POST", "/action/missing", "secret")
    check_condition(code == 200 and body["ok"] is False and "isn't installed" in body["message"], (code, body))
    code, body = request("POST", "/action/slow", "secret")
    check_condition(code == 200 and body == {"ok": False, "message": "It took too long"}, (code, body))
finally:
    srv.shutdown()
    srv.server_close()
    th.join(timeout=5)

print("PASS dashboard fetch and server")
PY
