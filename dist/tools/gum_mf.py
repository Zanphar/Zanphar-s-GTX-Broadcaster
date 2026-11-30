# Edge getUserMedia harness for the MF camera A/B. Reports the camera it opened,
# its negotiated size, and the mean luma of three sampled frames (0 = black/idle,
# ~120 = live picture from the running app).
# Usage: python tools/gum_mf.py <label-substring>   |   python tools/gum_mf.py
# Temporary test tool: delete when the tests are done.
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, HTTPServer

EDGE = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
PORT = 8765
PAGE = b"""<!doctype html><html><body><script>
const send = m => fetch('/report?m=' + encodeURIComponent(m));
const sleep = ms => new Promise(r => setTimeout(r, ms));
(async () => {
  try {
    const all = await navigator.mediaDevices.enumerateDevices();
    const cams = all.filter(d => d.kind === 'videoinput');
    send('devices: ' + cams.map(d => d.label).join(' | '));
    const want = new URLSearchParams(location.search).get('want');
    let opened = null;
    if (want) {
      const hit = cams.find(d => d.label.toLowerCase().includes(want.toLowerCase()));
      if (!hit) { send('ERR no device labelled ' + want); send('DONE'); return; }
      opened = await navigator.mediaDevices.getUserMedia({video: {deviceId: {exact: hit.deviceId}}});
    } else {
      opened = await navigator.mediaDevices.getUserMedia({video: true});
    }
    const track = opened.getVideoTracks()[0];
    const s = track.getSettings();
    send('OK ' + s.width + 'x' + s.height + ' @' + (s.frameRate || '?') + 'fps label=' + track.label);
    const v = document.createElement('video');
    v.srcObject = opened; v.muted = true; v.playsInline = true;
    await v.play();
    const cv = document.createElement('canvas'); cv.width = 64; cv.height = 48;
    const cx = cv.getContext('2d');
    for (let i = 1; i <= 3; ++i) {
      await sleep(600);
      cx.drawImage(v, 0, 0, 64, 48);
      const d = cx.getImageData(0, 0, 64, 48).data;
      let sum = 0;
      for (let k = 0; k < d.length; k += 4) sum += d[k];
      send('frame ' + i + ' mean=' + (sum / (d.length / 4)).toFixed(1) +
           ' t=' + v.currentTime.toFixed(2));
    }
    send('DONE');
  } catch (e) {
    send('ERR ' + (e && e.name) + ': ' + (e && e.message));
    send('DONE');
  }
})();
</script></body></html>"""


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        if self.path.startswith('/report'):
            msg = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query).get('m', [''])[0]
            print('  ' + msg, flush=True)
            if msg.startswith(('OK', 'ERR', 'devices')) or msg == 'DONE':
                REPORT.append(msg)
            self.send_response(204)
            self.end_headers()
            return
        self.send_response(200)
        self.send_header('Content-Type', 'text/html')
        self.end_headers()
        self.wfile.write(PAGE)


REPORT = []


def attempt(want, port):
    REPORT.clear()
    srv = HTTPServer(('127.0.0.1', port), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    prof = tempfile.mkdtemp(prefix='gum-')
    url = f'http://127.0.0.1:{port}/page.html'
    if want:
        url += '?want=' + urllib.parse.quote(want)
    edge = subprocess.Popen([
        EDGE, f'--user-data-dir={prof}', '--no-first-run', '--no-default-browser-check',
        '--use-fake-ui-for-media-stream', '--autoplay-policy=no-user-gesture-required', url,
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    deadline = time.time() + 45
    while time.time() < deadline and 'DONE' not in REPORT:
        time.sleep(0.5)
    edge.terminate()
    try:
        edge.wait(10)
    except Exception:
        edge.kill()
    srv.shutdown()
    srv.server_close()
    # A run where the page never reported is a harness failure, not a camera
    # verdict: retry it on another port once.
    return list(REPORT)


def main():
    want = sys.argv[1] if len(sys.argv) > 1 else ''
    for n in range(2):
        rep = attempt(want, PORT + n)
        if rep:
            break
        time.sleep(2)
    print('--- result ---')
    print('\n'.join(rep) if rep else 'NO REPORT (page never ran twice)')
    return 0 if any(m.startswith('OK') for m in rep) else 1


if __name__ == '__main__':
    sys.exit(main())
