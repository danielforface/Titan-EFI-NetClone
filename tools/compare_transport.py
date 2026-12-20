#!/usr/bin/env python3
"""Pair two X64 images on fresh throw-away VMs with identical RAW sources."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def trial(folder, binary, n, mib, results):
    binary = binary.resolve(strict=True)
    results.mkdir(parents=True)
    shutil.copyfile(binary, folder / 'NetCloneApp.efi')
    lab = folder / 'virtual_lab'
    logs = lab / 'logs'

    def run(script, *args, strict=True):
        return subprocess.run([sys.executable, str(ROOT / script), *map(str, args)],
                              cwd=folder, check=strict).returncode

    run('setup_env.py', '--source-mb', mib, '--dest-mb', mib, '--seed', 12345,
        '--netclone-efi', binary)
    source = lab / 'disks/source.img'
    digest = sha(source)
    assert source.stat().st_size == mib * 1048576
    assert digest == sha(lab / 'vmfs/server/source.img')
    if mib == 300:
        assert digest == '4a5ee1b1927913fed2e283078aa9efe6d6e41300c598b61a9877f30165a5b9ca'
    print('AB_INPUT', results.name, n, mib, digest, sha(binary), flush=True)
    status = run('test_runner.py', '--no-build', '--clients', n, '--timeout', 600, strict=False)
    for p in [lab / 'report.json', *logs.glob('*.txt')]:
        if p.is_file():
            shutil.copyfile(p, results / p.name)
    report = json.loads((lab / 'report.json').read_bytes())
    server = (logs / 'server_log.txt').read_text(errors='replace')
    rows = [row for row in server.splitlines()
            if row.startswith(('TX_', 'BATCH_ROUTE_RESULT', 'REPLAY_GUARD_RESULT',
                               'SERVER_UI_RESULT', 'REPAIR_PACE_RESULT', 'COHORT_FLUSHED'))]
    print('\n'.join(rows[-14:]), flush=True)
    run('tools/ab_pcap.py', logs, '--output', results / 'packets.json',
        '--clients', n, '--bytes', source.stat().st_size)
    if n == 1:
        run('tools/solo_pcap.py', logs, '--output', results / 'solo.json')
    packets = json.loads((results / 'packets.json').read_bytes())
    assert packets['status'] == 'TIMED' and packets['capture_complete']
    assert status == 0 and report['success'] and report['integrity']['match_all'], results
    i = report['integrity']
    assert i['source_sha256'] == digest == i['firmware_expanded_source_sha256']
    assert all(i[f'client{k}_dest_sha256'] == digest for k in range(1, n+1))
    assert i['all_receivers_udp_rx_quiesced']
    assert f'COHORT_FLUSHED: all {n} receivers' in server
    counts = {}
    for marker in ['TX_PIPE_RESULT', 'TX_REPAIR_PIPE_RESULT', 'BATCH_ROUTE_RESULT']:
        matches = re.findall('^' + marker + r' (.*)$', server, re.M)
        assert matches, marker
        counts[marker] = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', matches[-1])}
    assert counts['TX_PIPE_RESULT']['submitted'] == counts['TX_PIPE_RESULT']['completed']
    assert counts['TX_PIPE_RESULT']['completed'] == packets['server']['eof_sequence'] + 1
    repair = counts['TX_REPAIR_PIPE_RESULT']
    assert repair['submitted'] == repair['completed']+repair['failed']
    data = dict(binary_sha256=sha(binary), source_sha256=digest, mib=mib, clients=n,
                verified=True, counts=counts)
    (results / 'case.json').write_text(json.dumps(data, indent=2))
    print('AB_PASS', json.dumps(data), flush=True)
    return digest


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--before', required=True, type=Path)
    p.add_argument('--after', required=True, type=Path)
    p.add_argument('--clients', type=int, required=True, choices=[1, 2])
    p.add_argument('--mib', type=int, default=300, choices=[24, 64, 300])
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--order', choices=('AB','BA'), default='AB')
    a = p.parse_args()
    out = a.output.resolve()
    assert sha(a.before) != sha(a.after), 'identical builds'
    digests = []
    failures = []
    pair = [('before', a.before), ('after', a.after)]
    if a.order == 'BA':
        pair.reverse()
    for label, binary in pair:
        try:
            with tempfile.TemporaryDirectory(prefix='titan-ab-') as work:
                digests.append(trial(Path(work), binary, a.clients, a.mib, out / label))
        except Exception:
            import traceback
            traceback.print_exc()
            failures.append(label)
    if failures:
        raise RuntimeError(f'Incomplete pair: {failures}')
    assert len(digests) == 2 and digests[0] == digests[1], digests
    print('MATCHED_RAW_PAIR', a.clients, a.mib, digests[0])


if __name__ == '__main__':
    main()
