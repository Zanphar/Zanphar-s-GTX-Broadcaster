import collections

LOG = r"C:\Windows\Logs\CBS\CBS.log"
MARK = "Repr: Add missing payload:"
SEP = chr(92)

comps = collections.Counter()
samples = {}
total = 0
with open(LOG, "rb") as f:
    data = f.read().decode("utf-8", "ignore")

in_window = False
for line in data.splitlines():
    stamp = line[11:16]
    if "17:32" <= stamp <= "17:52":
        in_window = True
    elif "17:53" <= stamp <= "18:30":
        in_window = False
    if in_window and MARK in line:
        name = line.split(MARK, 1)[1].strip()
        comp = name.split(SEP)[0]
        comps[comp] += 1
        total += 1
        samples.setdefault(comp, name)

print("total repaired payloads:", total)
for comp, n in comps.most_common():
    print("  %4d  %s" % (n, comp))
    print("        e.g. %s" % samples[comp][:150])
