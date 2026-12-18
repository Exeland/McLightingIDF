"""Summarize paired AUDIO-2D-002A HOST replays (CSV from FX_AUDIO_2D_REPLAY)."""
import argparse
import csv
from pathlib import Path
from statistics import mean


def percentile(values, fraction):
    if not values:
        return ""
    return sorted(values)[max(0, int(len(values) * fraction + .999999) - 1)]


def summarize(rows, mode):
    commands = [r for r in rows if r['event'] == 'command']
    frames = [r for r in rows if r['event'] != 'command']
    extent = {119: 4, 120: 2}.get(mode, 256)
    advance = sum((int(b['phase']) - int(a['phase'])) % extent for a, b in zip(frames, frames[1:]))
    ms = int(commands[-1]['tick']) - int(commands[0]['tick']) + 40
    gaps = [int(b['tick']) - int(a['tick']) for a, b in zip(frames, frames[1:])]

    def runs(field, matches, eligible):
        changes = [r for i, r in enumerate(commands) if i == 0 or r[field] != commands[i-1][field]]
        latencies, accents, shown_accents = [], 0, 0
        eligible_runs = eligible_short = 0
        visible_lags = []
        for i, command in enumerate(changes):
            begin = int(command['tick'])
            end = int(changes[i+1]['tick']) if i+1 < len(changes) else ms+1
            available = [f for f in frames if begin <= int(f['tick']) < end and eligible(f)]
            first = next((f for f in available if matches(f, command)), None)
            eligible_runs += bool(available)
            if first is not None:
                latencies.append(int(first['tick'])-begin)
                visible_lags.append(int(first['tick'])-int(available[0]['tick']))
            if i+1 < len(changes) and end-begin <= 100:
                accents += 1
                shown_accents += first is not None
                eligible_short += bool(available)
        return len(changes), len(latencies), percentile(latencies, .95), max(latencies, default=''), accents, shown_accents, eligible_runs, eligible_short, max(visible_lags, default='')

    rgb = runs('rgb', lambda f, c: f['rgb']==c['rgb'] and int(f['rgb_match']),
               lambda f: int(f['base_energy']) and int(f['hal_b']))
    br = runs('brightness', lambda f, c: f['hal_b']==c['brightness'], lambda f: True)
    depth = [int(f['rgb_delta'])/(3*int(f['base_energy'])) for f in frames if int(f['base_energy'])]
    return [len(commands), len(frames), len([r for r in frames if r['event']=='step']), advance,
            round(advance*1000/ms, 3), round(len(frames)*1000/ms, 3), max(gaps, default=''),
            round(mean(depth), 4) if depth else '', *rgb, *br]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    directory = args.directory
    columns = ['sequence','implementation','mode','commands','frames','rendered_step_frames','phase_advance',
               'phase_units_per_sec','frames_per_sec','max_frame_gap_ms','mean_rgb_shift',
               'rgb_runs','rgb_displayed','rgb_p95_ms','rgb_max_ms','rgb_short','rgb_short_displayed','rgb_eligible','rgb_short_eligible','rgb_first_visible_max_ms',
               'brightness_runs','brightness_displayed','brightness_p95_ms','brightness_max_ms','brightness_short','brightness_short_displayed','brightness_eligible','brightness_short_eligible','brightness_first_visible_max_ms']
    with (directory/'comparison.csv').open('w', newline='') as output:
        writer = csv.writer(output)
        writer.writerow(columns)
        for path in sorted((directory/'input').glob('*.csv')):
            for version in ('old','new'):
                with (directory/version/path.name).open(newline='') as data:
                    rows = list(csv.DictReader(data))
                for mode in range(113,129):
                    writer.writerow([path.stem,version,mode,*summarize([r for r in rows if int(r['mode'])==mode],mode)])


if __name__ == '__main__':
    main()
