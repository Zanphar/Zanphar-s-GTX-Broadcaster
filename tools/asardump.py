"""Extract NVIDIA Broadcast UI bundle files from app.asar for look-and-feel study."""
import struct, json, sys, os, re

ASAR = r"C:\Program Files\NVIDIA Corporation\NVIDIA Broadcast\resources\app.asar"
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "nv-ref")

def load_index():
    with open(ASAR, "rb") as f:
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
    files = dict(walk(idx["files"]))
    # UI bundle: /build/static/{css,js} + /build/index.html
    want = [p for p in files if p.startswith("/build/static/") or p in ("/build/index.html",)]
    print(len(want), "bundle files")
    os.makedirs(OUT, exist_ok=True)
    for p in sorted(want):
        e = files[p]
        if e.get("size", 0) > 8000000:
            print("skip big:", p, e["size"])
            continue
        data = read_file(e, base)
        outp = os.path.join(OUT, p.lstrip("/").replace("/", "_"))
        open(outp, "wb").write(data)
        print("wrote", outp, len(data))

if __name__ == "__main__":
    main()
