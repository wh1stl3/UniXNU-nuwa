#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""1-click 4 KiB re-sign + LAN HTTPS OTA sideload server for nuwa iOS 16 AppSync.

Usage:
  python3 scripts/nuwa_sideload_ota.py <App.ipa> [--host 192.168.1.2] [--port 8443] [--http-port 8080] [--skip-resign]

Workflow on device (3 steps):
  1. Open Safari on nuwa -> http://<host>:<http-port>/ -> tap "Install CA Profile"
     and trust it in Settings -> General -> About -> Certificate Trust Settings.
  2. Open https://<host>:<port>/ (or tap the link on the HTTP page) and tap "Install App".
  3. Confirm the iOS install prompt and launch the app from the Home Screen.
"""
from __future__ import annotations

import argparse
import base64
import functools
import html
import http.client
import http.server
import plistlib
import socket
import ssl
import subprocess
import sys
import threading
import urllib.parse
import uuid
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_CA_DIR = ROOT / "out" / "ota-ca"
RESIGN_SCRIPT = ROOT / "scripts" / "resign_ipa_4k.py"


def detect_lan_ip() -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("192.168.1.1", 80))
        return s.getsockname()[0]
    except OSError:
        return "192.168.1.2"
    finally:
        s.close()


def read_ipa_metadata(ipa_path: Path) -> tuple[str, str, str]:
    with zipfile.ZipFile(ipa_path) as zf:
        candidates = [
            n for n in zf.namelist()
            if n.startswith("Payload/") and n.endswith(".app/Info.plist") and n.count("/") == 2
        ]
        if not candidates:
            raise ValueError(f"No Payload/*.app/Info.plist found in {ipa_path}")
        info = plistlib.loads(zf.read(candidates[0]))
    bundle_id = str(info["CFBundleIdentifier"])
    version = str(info.get("CFBundleShortVersionString") or info.get("CFBundleVersion") or "1.0")
    title = str(info.get("CFBundleDisplayName") or info.get("CFBundleName") or bundle_id)
    return bundle_id, version, title


def ensure_ca_and_cert(ca_dir: Path, host_ip: str) -> tuple[Path, Path, Path]:
    ca_dir.mkdir(parents=True, exist_ok=True)
    ca_key = ca_dir / "ca.key"
    ca_crt = ca_dir / "ca.crt"
    ca_der = ca_dir / "ca.der"
    if not (ca_key.is_file() and ca_crt.is_file() and ca_der.is_file()):
        subprocess.check_call(["openssl", "genrsa", "-out", str(ca_key), "2048"],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        ca_ext = ca_dir / "ca.ext"
        ca_ext.write_text(
            "[req]\ndistinguished_name=dn\nx509_extensions=v3_ca\nprompt=no\n"
            "[dn]\nCN=Nuwa Local OTA Root CA\n"
            "[v3_ca]\nbasicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\n"
            "subjectKeyIdentifier=hash\n",
            encoding="utf-8",
        )
        subprocess.check_call([
            "openssl", "req", "-x509", "-new", "-nodes",
            "-key", str(ca_key), "-sha256", "-days", "3650",
            "-config", str(ca_ext), "-out", str(ca_crt),
        ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.check_call([
            "openssl", "x509", "-in", str(ca_crt), "-outform", "DER", "-out", str(ca_der),
        ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    srv_key = ca_dir / "server.key"
    srv_csr = ca_dir / "server.csr"
    srv_crt = ca_dir / "server.crt"
    srv_ext = ca_dir / "server.ext"
    srv_ip_marker = ca_dir / "server.ip"
    if not (srv_key.is_file() and srv_crt.is_file() and srv_ip_marker.is_file() and srv_ip_marker.read_text().strip() == host_ip):
        subprocess.check_call(["openssl", "genrsa", "-out", str(srv_key), "2048"],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.check_call([
            "openssl", "req", "-new", "-key", str(srv_key),
            "-subj", f"/CN={host_ip}", "-out", str(srv_csr),
        ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        srv_ext.write_text(
            f"basicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\n"
            f"extendedKeyUsage=serverAuth\nsubjectAltName=IP:{host_ip}\n",
            encoding="utf-8",
        )
        subprocess.check_call([
            "openssl", "x509", "-req", "-in", str(srv_csr),
            "-CA", str(ca_crt), "-CAkey", str(ca_key), "-CAcreateserial",
            "-out", str(srv_crt), "-days", "825", "-sha256", "-extfile", str(srv_ext),
        ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        srv_ip_marker.write_text(host_ip + "\n", encoding="utf-8")
    return ca_der, srv_crt, srv_key


def build_mobileconfig(ca_der: bytes) -> bytes:
    profile = {
        "PayloadContent": [{
            "PayloadCertificateFileName": "NuwaOTA-CA.cer",
            "PayloadContent": ca_der,
            "PayloadDescription": "Nuwa Local OTA Root CA",
            "PayloadDisplayName": "Nuwa Local OTA Root CA",
            "PayloadIdentifier": "org.unixnu.nuwa.ota-ca.cert",
            "PayloadType": "com.apple.security.root",
            "PayloadUUID": str(uuid.uuid5(uuid.NAMESPACE_DNS, "org.unixnu.nuwa.ota-ca.cert")).upper(),
            "PayloadVersion": 1,
        }],
        "PayloadDescription": "Trusts the local Nuwa HTTPS OTA server for 4K-resigned IPA sideloading.",
        "PayloadDisplayName": "Nuwa Local OTA CA",
        "PayloadIdentifier": "org.unixnu.nuwa.ota-ca",
        "PayloadOrganization": "UniXNU nuwa",
        "PayloadRemovalDisallowed": False,
        "PayloadType": "Configuration",
        "PayloadUUID": str(uuid.uuid5(uuid.NAMESPACE_DNS, "org.unixnu.nuwa.ota-ca")).upper(),
        "PayloadVersion": 1,
    }
    return plistlib.dumps(profile, fmt=plistlib.FMT_XML)


def build_manifest(ipa_url: str, bundle_id: str, version: str, title: str) -> bytes:
    manifest = {
        "items": [{
            "assets": [{
                "kind": "software-package",
                "url": ipa_url,
            }],
            "metadata": {
                "bundle-identifier": bundle_id,
                "bundle-version": version,
                "kind": "software",
                "title": title,
            },
        }]
    }
    return plistlib.dumps(manifest, fmt=plistlib.FMT_XML)


class OtaHandler(http.server.BaseHTTPRequestHandler):
    server_version = "NuwaOTA/1.0"

    def __init__(self, *args, state: dict, **kwargs):
        self.state = state
        super().__init__(*args, **kwargs)

    def _send(self, code: int, ctype: str, body: bytes) -> None:
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:
        path = self.path.split("?", 1)[0]
        if path == "/ca.mobileconfig":
            self._send(200, "application/x-apple-aspen-config", self.state["mobileconfig"])
        elif path in ("/ca.cer", "/ca.crt"):
            self._send(200, "application/pkix-cert", self.state["ca_der"])
        elif path == "/manifest.plist":
            self._send(200, "text/xml; charset=utf-8", self.state["manifest"])
        elif path == "/app.ipa":
            data = self.state["ipa_bytes"]
            self._send(200, "application/octet-stream", data)
        elif path == "/":
            host = self.state["host"]
            https_port = self.state["port"]
            http_port = self.state["http_port"]
            title = html.escape(self.state["title"])
            bid = html.escape(self.state["bundle_id"])
            ver = html.escape(self.state["version"])
            itms = f"itms-services://?action=download-manifest&url=https://{host}:{https_port}/manifest.plist"
            page = f"""<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Nuwa OTA Sideload - {title}</title>
<style>
body{{font-family:-apple-system,sans-serif;background:#111;color:#eee;padding:24px;text-align:center}}
.card{{max-width:420px;margin:20px auto;background:#1e1e22;border-radius:18px;padding:24px}}
.btn{{display:block;margin:14px 0;padding:16px;border-radius:12px;text-decoration:none;font-weight:600;font-size:18px}}
.install{{background:#0a84ff;color:#fff}}
.ca{{background:#30d158;color:#000}}
.sub{{color:#aaa;font-size:14px;word-break:break-all}}
</style></head><body><div class="card">
<h2>{title}</h2>
<p class="sub">{bid} (v{ver})</p>
<a class="btn ca" href="http://{host}:{http_port}/ca.mobileconfig">1. Install Local OTA CA</a>
<a class="btn install" href="{html.escape(itms)}">2. Install App (OTA)</a>
<p class="sub">After step 1: Settings -> Profile Downloaded -> Install, then General -> About -> Certificate Trust Settings -> Enable.</p>
<p class="sub"><a style="color:#64d2ff" href="https://{host}:{https_port}/">Open HTTPS page</a></p>
</div></body></html>""".encode("utf-8")
            self._send(200, "text/html; charset=utf-8", page)
        else:
            self._send(404, "text/plain", b"Not Found\n")

    def log_message(self, fmt: str, *args) -> None:
        print(f"[{self.client_address[0]}] " + (fmt % args), flush=True)


def push_ipa(ipa_path: Path, bundle_id: str, title: str, version: str, device_ip: str, port: int) -> int:
    """Push a 4 KiB-signed .ipa to /usr/libexec/unixnu-appinst --daemon on the device."""
    conn = http.client.HTTPConnection(device_ip, port, timeout=15)
    try:
        conn.request("GET", "/health")
        resp = conn.getresponse()
        health = resp.read().decode("utf-8", errors="replace").strip()
        if resp.status != 200 or health != "nuwa-appinst-ok":
            print(f"ERROR: unexpected /health response from {device_ip}:{port}: {resp.status} {health!r}", file=sys.stderr)
            return 1
    finally:
        conn.close()

    data = ipa_path.read_bytes()
    print(f"Pushing {title} ({bundle_id} v{version}, {len(data)} B) -> http://{device_ip}:{port}/install ...", flush=True)
    conn = http.client.HTTPConnection(device_ip, port, timeout=120)
    try:
        q = urllib.parse.urlencode({"bundle_id": bundle_id})
        conn.request(
            "POST",
            f"/install?{q}",
            body=data,
            headers={
                "Content-Type": "application/octet-stream",
                "Content-Length": str(len(data)),
            },
        )
        resp = conn.getresponse()
        body = resp.read().decode("utf-8", errors="replace").strip()
        print(f"Device response: HTTP {resp.status} {resp.reason} - {body}", flush=True)
        return 0 if resp.status == 200 else 1
    finally:
        conn.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("ipa", type=Path, help="Input .ipa file")
    ap.add_argument("--push", default=None, metavar="DEVICE_IP", help="Push 4K-resigned .ipa directly to unixnu-appinst --daemon on DEVICE_IP")
    ap.add_argument("--push-port", type=int, default=18444, help="Device unixnu-appinst daemon port (default: 18444)")
    ap.add_argument("--ota", action="store_true", help="Run LAN HTTPS OTA server (default if --push is not given)")
    ap.add_argument("--host", default=None, help="LAN IP reachable from device (default: auto-detect)")
    ap.add_argument("--port", type=int, default=8443, help="HTTPS OTA port (default: 8443)")
    ap.add_argument("--http-port", type=int, default=8080, help="HTTP CA/landing port (default: 8080)")
    ap.add_argument("--skip-resign", action="store_true", help="Serve/push the input .ipa directly without 4K resign")
    ap.add_argument("--ssh-host", default="macos-vm", help="macOS host for 4K resign")
    ap.add_argument("--ca-dir", type=Path, default=DEFAULT_CA_DIR)
    args = ap.parse_args()

    if not args.ipa.is_file():
        raise SystemExit(f"IPA not found: {args.ipa}")

    ipa_to_serve = args.ipa
    if not args.skip_resign:
        resigned = args.ipa.with_name(args.ipa.stem + "-4k.ipa")
        subprocess.check_call([sys.executable, str(RESIGN_SCRIPT), str(args.ipa), str(resigned), "--ssh-host", args.ssh_host])
        ipa_to_serve = resigned

    bundle_id, version, title = read_ipa_metadata(ipa_to_serve)
    if args.push:
        return push_ipa(ipa_to_serve, bundle_id, title, version, args.push, args.push_port)

    host = args.host or detect_lan_ip()
    ca_der_path, srv_crt, srv_key = ensure_ca_and_cert(args.ca_dir, host)
    ca_der = ca_der_path.read_bytes()

    state = {
        "host": host,
        "port": args.port,
        "http_port": args.http_port,
        "bundle_id": bundle_id,
        "version": version,
        "title": title,
        "ca_der": ca_der,
        "mobileconfig": build_mobileconfig(ca_der),
        "manifest": build_manifest(f"https://{host}:{args.port}/app.ipa", bundle_id, version, title),
        "ipa_bytes": ipa_to_serve.read_bytes(),
    }

    handler = functools.partial(OtaHandler, state=state)
    http_srv = http.server.ThreadingHTTPServer(("0.0.0.0", args.http_port), handler)
    https_srv = http.server.ThreadingHTTPServer(("0.0.0.0", args.port), handler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(certfile=str(srv_crt), keyfile=str(srv_key))
    https_srv.socket = ctx.wrap_socket(https_srv.socket, server_side=True)

    print(f"Serving {title} ({bundle_id} v{version}, {len(state['ipa_bytes'])} B)", flush=True)
    print(f"  HTTP  (CA + landing): http://{host}:{args.http_port}/", flush=True)
    print(f"  HTTPS (OTA manifest): https://{host}:{args.port}/", flush=True)

    t = threading.Thread(target=http_srv.serve_forever, daemon=True)
    t.start()
    try:
        https_srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        http_srv.shutdown()
        https_srv.shutdown()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
