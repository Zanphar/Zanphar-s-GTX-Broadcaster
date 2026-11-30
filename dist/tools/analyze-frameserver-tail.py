import csv

CSV = r"tools\frameserver.csv"
TARGET_PID = "8312"
NOISE = ("Image File Execution Options", "RaiseExceptionOnPossibleDeadlock",
         "Session Manager\\")

csv.field_size_limit(10_000_000)

found = []
allops = []

with open(CSV, newline="", encoding="utf-8", errors="replace") as f:
    for row in csv.DictReader(f):
        if row.get("PID") != TARGET_PID:
            continue
        allops.append(row)
        res = row.get("Result", "")
        path = row.get("Path", "")
        if "NOT FOUND" in res.upper() and not any(n in path for n in NOISE):
            found.append(row)

print("=== ordered not-found accesses (%d) ===" % len(found))
for row in found:
    print("%s  %-22s %-45s %s" % (row.get("Time of Day", ""), row.get("Operation"),
                                  row.get("Path", "")[:110], row.get("Result", "")))

print("\n=== last 45 operations before exit ===")
for row in allops[-45:]:
    print("%s  %-22s %-70s %s" % (row.get("Time of Day", ""), row.get("Operation"),
                                  row.get("Path", "")[:100], row.get("Result", "")))
