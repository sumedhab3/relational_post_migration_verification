import os
import re
import csv

ROUND_RE = re.compile(r'Round\s+\d+:\s*src→ver\s+(\d+)\s*B,\s*ver→src\s+(\d+)\s*B')
ROUNDS_RE = re.compile(r'Rounds\s*:\s*(\d+)')
SECTION_RE = re.compile(r'===\s*(.+?)\s*===')
CPU_RE = re.compile(r'CPU time\s*:\s*([\d.]+)\s*ms')
HEAP_RE = re.compile(r'Heap growth\s*:\s*(-?\d+)\s*B')
TOTAL_BYTES_RE = re.compile(r'Total bytes\s*:\s*(\d+)\s*B')

COLUMNS = [
    'log_name',
    'method',
    'error type and size',
    'average source time (ms)',
    'average target time (ms)',
    'average maximum source heap growth (B)',
    'average maximum target heap growth (B)',
    'number of rounds',
    'total source->target bits',
    'average target->source bits',
    'average source->target bits',
    'total target->source bits',
    'total communication cost (B)',
    'cost (ms)',
]

bandwidth = 1e9 # bits/second
RTT = 1000 # ms

#---------------------------------------------------------------------

def parse_log(path):
    name = os.path.basename(path)
    # e.g. SS_vs_SS_R_trunc_size4_riblt_20260615_210021.log -> R_trunc_size4, riblt
    #      NN_vs_NN_mbt_rlh_20260825_020148.log            -> none, mbt_rlh
    # the last two parts are always the date and time
    parts = name.split('_')
    if len(parts) > 6 and parts[5].startswith('size'):
        error = '_'.join(parts[3:6])
        method = '_'.join(parts[6:-2])
    else:
        error = 'none'
        method = '_'.join(parts[3:-2])

    src_to_tgt = []
    tgt_to_src = []
    num_rounds = None
    total_bytes = None
    section = None
    # SOURCE COST / VERIFIER COST blocks share the same line format
    cpu = {}
    heap = {}

    with open(path, encoding='utf-8') as f:
        for line in f:
            m = SECTION_RE.search(line)
            if m:
                section = m.group(1)
                continue
            m = CPU_RE.search(line)
            if m:
                cpu[section] = float(m.group(1))
                continue
            m = HEAP_RE.search(line)
            if m:
                heap[section] = int(m.group(1))
                continue
            m = TOTAL_BYTES_RE.search(line)
            if m:
                total_bytes = int(m.group(1))
                continue
            m = ROUND_RE.search(line)
            if m:
                src_to_tgt.append(int(m.group(1)))  # log reports bytes
                tgt_to_src.append(int(m.group(2)))
                continue
            m = ROUNDS_RE.search(line)
            if m:
                num_rounds = int(m.group(1))

    if num_rounds is None:
        num_rounds = len(src_to_tgt)

    n = len(src_to_tgt)
    total_st = sum(src_to_tgt)
    total_ts = sum(tgt_to_src)
    if total_bytes is None:
        total_bytes = total_st + total_ts

    src_time = cpu.get('SOURCE COST', '')
    tgt_time = cpu.get('VERIFIER COST', '')
    # cost = source time + target time + transfer time + round-trip latency, all in ms
    if src_time == '' or tgt_time == '':
        cost = ''
    else:
        transfer_ms = total_bytes * 8 / bandwidth * 1000
        cost = src_time + tgt_time + transfer_ms + num_rounds * RTT

    return [
        name,
        method,
        error,
        src_time,
        tgt_time,
        heap.get('SOURCE COST', ''),
        heap.get('VERIFIER COST', ''),
        num_rounds,
        total_st,
        total_ts / n if n else 0,
        total_st / n if n else 0,
        total_ts,
        total_bytes,
        cost,
    ]

#---------------------------------------------------------------------

if __name__ == '__main__':
    run_dir = os.getcwd()
    out_path = os.path.join(run_dir, 'comm_and_rounds.csv')

    logs = sorted(
        os.path.join(root, f)
        for root, _, files in os.walk(run_dir)
        for f in files
        if f.endswith('.log') and f.split('_')[1:2] == ['vs']  # skip non-experiment logs
    )

    with open(out_path, 'w', newline='') as out:
        writer = csv.writer(out)
        writer.writerow(COLUMNS)
        for log in logs:
            writer.writerow(parse_log(log))

    print(f'Wrote {len(logs)} rows to {out_path}')
