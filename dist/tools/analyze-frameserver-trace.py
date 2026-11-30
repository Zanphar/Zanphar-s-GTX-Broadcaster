import csv
import collections
import sys

CSV = r"tools\frameserver.csv"
TARGET_PID = "8312"

csv.field_size_limit(10_000_000)

rows = 0
by_result = collections.Counter()
interesting = []
pids = collections.Counter()

with open(CSV, newline="", encoding="utf-8", errors="replace") as f:
    r = csv.DictReader(f)
    for row in r:
        rows += 1
        pid = row.get("PID", "")
        pids[(row.get("Process Name", ""), pid)] += 1
        if pid != TARGET_PID:
            continue
        res = row.get("Result", "")
        by_result[res] += 1
        if "NOT FOUND" in res.upper() or "NOTFOUND" in res.upper():
            interesting.append(row)

print("total rows:", rows)
print("processes seen (top 8):")
for (name, pid), n in pids.most_common(8):
    print("   %-28s pid=%-6s %d" % (name, pid, n))
print("\nresults for pid", TARGET_PID, ":")
for res, n in by_result.most_common(15):
    print("   %-40s %d" % (res, n))

print("\nnot-found operations (%d):" % len(interesting))
seen = set()
for row in interesting:
    key = (row.get("Operation"), row.get("Path"))
    if key in seen:
        continue
    seen.add(key)
    print("  [%s] %s -> %s" % (row.get("Operation"), row.get("Path"), row.get("Result")))
