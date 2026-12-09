import datetime, sys, json
for _f in (sys.stdin, sys.stdout, sys.stderr):  # UTF-8 también en Windows
    try: _f.reconfigure(encoding="utf-8", errors="replace")
    except Exception: pass
sys.stdin.read()
print(datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"))
