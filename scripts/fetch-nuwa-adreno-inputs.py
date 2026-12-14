#!/usr/bin/env python3
"""Fetch SHA-pinned Adreno Linux/Mesa sources and shared SQE/GMU firmware for nuwa.

Follows UniXNU/scripts/fetch-adreno-inputs.py semantics while excluding any foreign
board zap firmware; nuwa's a740_zap.mbn is extracted strictly from nuwa's own OTA.
Never executes firmware.
"""
import argparse
import base64
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import urllib.parse
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_PINS = ROOT / 'scripts/data/nuwa-adreno-inputs.json'
TOKEN = os.environ.get('GITHUB_TOKEN') or os.environ.get('GH_TOKEN')


def fetch(item):
    kind, name, path, url, expected, blob, encoding = item
    if path.exists():
        data = path.read_bytes()
        source_mode = 'cached'
    else:
        headers = {'User-Agent': 'nuwa-offline-adreno-audit'}
        if TOKEN and urllib.parse.urlsplit(url).hostname in ('api.github.com', 'raw.githubusercontent.com'):
            headers['Authorization'] = f'Bearer {TOKEN}'
        request = urllib.request.Request(url, headers=headers)
        with urllib.request.urlopen(request, timeout=30) as response:
            data = response.read()
        if blob:
            data = base64.b64decode(json.loads(data)['content'])
        elif encoding == 'gitiles-base64':
            data = base64.b64decode(data, validate=False)
        source_mode = 'fetched'
    sha256 = hashlib.sha256(data).hexdigest()
    if sha256 != expected['sha256'] or (expected.get('bytes') and len(data) != expected['bytes']):
        raise ValueError(f'Pinned input hash/size differs: {path.name} (got {len(data)} B, {sha256})')
    blob_sha1 = None
    if blob:
        blob_sha1 = hashlib.sha1(('blob ' + str(len(data)) + '\0').encode() + data).hexdigest()
        if blob_sha1 != blob:
            raise ValueError(f'Pinned Git blob identity differs: {path.name} (got {blob_sha1})')
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return {
        'kind': kind,
        'name': name,
        'path': str(path),
        'url': url,
        'bytes': len(data),
        'sha256': sha256,
        'git_blob_sha1': blob_sha1,
        'mode': source_mode,
    }


def build_jobs(pins, firmware_only=False):
    jobs = []
    if not firmware_only:
        linux = pins['linux']
        for name, expected in linux['files'].items():
            url = linux['repository'].replace('https://github.com/', 'https://raw.githubusercontent.com/') + '/' + linux['commit'] + '/' + name
            jobs.append(('linux', name, ROOT / '.cache/adreno-source' / name, url, expected, None, None))
        mesa = pins['mesa']
        for name, expected in mesa['files'].items():
            url = mesa['mirror'] + '/+/' + mesa['commit'] + '/' + name + '?format=TEXT'
            jobs.append(('mesa', name, ROOT / '.cache/adreno-source/mesa' / name, url, expected, None, 'gitiles-base64'))
    firmware = pins['firmware']
    for name, expected in firmware['files'].items():
        if 'zap' in name or 'sheng' in name:
            raise ValueError(f'Refusing non-nuwa board zap entry in firmware pins: {name}')
        blob = expected['git_blob_sha1']
        url = firmware['repository'].replace('https://github.com/', 'https://api.github.com/repos/') + '/git/blobs/' + blob
        jobs.append(('firmware', name, ROOT / '.cache/firmware/nuwa-gpu' / name, url, expected, blob, None))
    return jobs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pins', type=Path, default=DEFAULT_PINS)
    parser.add_argument('--firmware-only', action='store_true')
    parser.add_argument('--report', type=Path, help='Optional JSON receipt output path')
    args = parser.parse_args()
    pins = json.loads(args.pins.read_text())
    jobs = build_jobs(pins, firmware_only=args.firmware_only)
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as executor:
        results = list(executor.map(fetch, jobs))
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps({
            'pins_file': str(args.pins),
            'firmware_repository': pins['firmware']['repository'],
            'firmware_tree_sha': pins['firmware']['tree_sha'],
            'linux_repository': pins['linux']['repository'],
            'linux_commit': pins['linux']['commit'],
            'mesa_commit': pins['mesa']['commit'],
            'entries': results,
        }, indent=2) + '\n')
    total_bytes = sum(r['bytes'] for r in results)
    print(f'PASS: {len(results)} exact source/firmware inputs, {total_bytes} bytes; no GPU execution/authenticity claim')


if __name__ == '__main__':
    main()
