"""Extract camera-stack events from a WPR XML dump.

tracerpt writes every provider into one huge XML file; this keeps only the
interesting providers and flattens each event to one readable line, with time
and process id so events from different hosts (Camera app vs svchost -k Camera)
can be told apart.

usage:
  python wpr-frame-events.py <in.xml> <out.txt>          # camera/MF providers
  python wpr-frame-events.py <in.xml> <out.txt> name     # match provider or
                                                         # event name instead
"""
import sys
import xml.etree.ElementTree as ET

NS = "{http://schemas.microsoft.com/win/2004/08/events/event}"
TNS = "{http://schemas.microsoft.com/win/2004/08/events/trace}"

WANTED = {
    "9e22a3ed-7b32-4b99-b6c2-21dd6ace01e1": "MF-FrameServer",
    "2e35aaeb-857f-4beb-a418-2e6c0e54d988": "UMDF-UserMode",
    "485e7de9-0a80-11d8-ad15-505054503030": "UMDF-Trace",
    "bc97b970-d001-482f-8745-b8d7d5759f99": "MF-Platform",
    "b8197c10-845f-40ca-82ab-9341e98cfc2b": "MF-CaptureEngine",
}
NAME_HINTS = ("frameserver", "camera")


def text(node, path):
    found = node.find(path) if node is not None else None
    return (found.text or "") if found is not None and found.text else ""


def main():
    src, dst = sys.argv[1], sys.argv[2]
    by_name = len(sys.argv) > 3 and sys.argv[3] == "name"
    kept = total = 0
    with open(dst, "w", encoding="utf-8") as out:
        for kind, el in ET.iterparse(src, events=("end",)):
            if kind != "end" or el.tag != NS + "Event":
                continue
            total += 1
            sysel = el.find(NS + "System")
            guid = ""
            if sysel is not None:
                prov = sysel.find(NS + "Provider")
                if prov is not None:
                    # tracerpt writes GUIDs brace-wrapped: {9e22a3ed-...}
                    guid = (prov.get("Guid") or "").strip("{} ").lower()

            label = WANTED.get(guid, "")
            if not by_name and not label:
                el.clear()
                continue

            ts_el = sysel.find(NS + "TimeCreated") if sysel is not None else None
            ts = (ts_el.get("SystemTime") or "") if ts_el is not None else ""
            clock = ts[11:23] if len(ts) > 23 else ts

            eid = text(sysel, NS + "EventID").strip()
            level = text(sysel, NS + "Level").strip()
            exec_el = sysel.find(NS + "Execution") if sysel is not None else None
            pid = (exec_el.get("ProcessID") or "") if exec_el is not None else ""
            tid = (exec_el.get("ThreadID") or "") if exec_el is not None else ""

            rendered = provname = ""
            accessor = el.find(NS + "RenderingInfo")
            if accessor is not None:
                pn = accessor.find(TNS + "Provider")
                if pn is not None and pn.text:
                    provname = pn.text.strip()
                en = accessor.find(TNS + "EventName")
                if en is not None and en.text:
                    rendered = en.text.strip()

            if by_name:
                hay = (provname + " " + rendered).lower()
                if not any(h in hay for h in NAME_HINTS):
                    el.clear()
                    continue
                label = provname or guid

            fields = []
            for data in el.iter(NS + "Data"):
                name = data.get("Name") or "?"
                value = (data.text or "").strip().replace("\n", " ")
                if len(value) > 140:
                    value = value[:137] + "..."
                fields.append("%s=%s" % (name, value))

            out.write("%s pid=%-6s tid=%-6s %-16s id=%-4s lvl=%-2s %s%s\n" % (
                clock, pid, tid, label, eid, level,
                (rendered + " :: ") if rendered else "",
                " | ".join(fields)))
            kept += 1
            el.clear()

    print("events scanned: %d, kept: %d -> %s" % (total, kept, dst))


if __name__ == "__main__":
    main()
