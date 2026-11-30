"""Pull every event belonging to one PID out of a huge tracerpt XML dump.

tracerpt renders kernel events into a single flat XML file that can be many
gigabytes; ElementTree would choke on it, so this scans <Event> blocks as text
one line at a time and keeps only blocks whose execution ProcessID (or an
EventData ProcessId field) matches, which is how a FrameServer start is
isolated inside a system-wide trace.

usage: python xml-pid-filter.py <in.xml> <pid> <out.txt>
"""
import re
import sys

TIME_RE = re.compile(r'<TimeCreated SystemTime="([^"]+)"')
EID_RE = re.compile(r"<EventID>(\d+)</EventID>")
GUID_RE = re.compile(r'<Provider Guid="\{([^}]+)\}"')
NAME_RE = re.compile(r'<EventName[^>]*>([^<]+)</EventName>')
DATA_RE = re.compile(r'<Data Name="([^"]*)">([^<]*)</Data>')
EXEC_RE = re.compile(r'<Execution ProcessID="(\d+)"')
DATAPID_RE = re.compile(r'<Data Name="ProcessId">\s*(\d+)')
DATATID_RE = re.compile(r'<Data Name="ThreadId">\s*(\d+)')
OPCODE_RE = re.compile(r"<Opcode>(\d+)</Opcode>")


def main():
    src, pid, dst = sys.argv[1], sys.argv[2], sys.argv[3]
    pid_i = int(pid)
    kept = 0
    blocks = 0
    buf = []
    inside = False

    with open(src, "r", encoding="utf-8", errors="replace") as fh, \
            open(dst, "w", encoding="utf-8") as out:
        for line in fh:
            if not inside:
                if "<Event " in line or line.startswith("<Event>"):
                    inside = True
                    buf = [line]
                continue
            buf.append(line)
            if "</Event>" in line:
                inside = False
                blocks += 1
                text = "".join(buf)
                buf = []
                m = EXEC_RE.search(text)
                own = int(m.group(1)) if m else -1
                if own != pid_i:
                    m2 = DATAPID_RE.search(text)
                    if not m2 or int(m2.group(1)) != pid_i:
                        continue

                tm = TIME_RE.search(text)
                clock = tm.group(1)[11:23] if tm else "?"
                em = EID_RE.search(text)
                eid = em.group(1) if em else "?"
                gm = GUID_RE.search(text)
                guid = gm.group(1)[:8] if gm else "?"
                nm = NAME_RE.search(text)
                name = nm.group(1) if nm else ""
                om = OPCODE_RE.search(text)
                opcode = om.group(1) if om else "?"

                fields = []
                for dn, dv in DATA_RE.findall(text):
                    dv = dv.strip().replace("\n", " ")
                    if len(dv) > 100:
                        dv = dv[:97] + "..."
                    fields.append("%s=%s" % (dn, dv))

                out.write("%s pid=%s guid=%s id=%s op=%s %s :: %s\n" % (
                    clock, pid, guid, eid, opcode, name, " | ".join(fields)))
                kept += 1

    print("blocks: %d, kept for pid %s: %d -> %s" % (blocks, pid, kept, dst))


if __name__ == "__main__":
    main()
