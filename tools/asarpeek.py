"""Inspect NVIDIA Broadcast's app.asar: list UI files, dump CSS colors/layout."""
import struct, json, sys, re, collections

ASAR = r"C:\Program Files\NVIDIA Corporation\NVIDIA Broadcast\resources\app.asar"

def load_index():
    with open(ASAR, "rb") as f:
        # asar: [u32 size-pickle len][u32 header-buf len][u32 payload len][u32 json len][json]
        f.read(4)
        header_buf_len = struct.unpack("<I", f.read(4))[0]
        f.read(4)
        json_len = struct.unpack("<I", f.read(4))[0]
        js = f.read(json_len).decode("utf-8")
        data_base = 8 + header_buf_len
    return json.loads(js), data_base

def walk(node, path=""):
    for name, e in node.items():
        pp = path + "/" + name
        if "files" in e:
            yield from walk(e["files"], pp)
        else:
            yield pp, e

def read_file(entry, data_base):
    off = int(entry.get("offset", "0"))
    size = entry.get("size", 0)
    with open(ASAR, "rb") as f:
        f.seek(data_base + off)
        return f.read(size)

def main():
    idx, base = load_index()
    files = list(walk(idx["files"]))
    print("total files:", len(files))
    exts = collections.Counter()
    for pp, e in files:
        ext = pp.rsplit(".", 1)[-1].lower() if "." in pp else ""
        exts[ext] += 1
    print("extensions:", exts.most_common(30))

    # UI-relevant files: css/html + js bundles that mention theme/color
    interesting = [pp for pp, e in files
                   if pp.endswith((".css", ".html"))
                   or (pp.endswith(".js") and e.get("size", 0) < 600000)]
    print("candidate UI files:", len(interesting))
    for pp in sorted(interesting)[:80]:
        print("  ", pp)

if __name__ == "__main__":
    mode = sys.argv[1] if len(sys.argv) > 1 else "list"
    if mode == "list":
        main()
