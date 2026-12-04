#!/usr/bin/env python3
"""Build the Cal-V2 pulse compiler on a Mac and check it (Python 3, clang++ with Rosetta; nothing here runs on the lab PC).

    python3 firmware/tests/mac_check.py [--lab DAYFOLDER] [--gui FREQ_SCAN_GUI_REPO]

Builds firmware/NewDDS2-Cooling2.0-Cal-V2 for x86_64 in a temporary folder (stubs/ stands in for windows.h and
NIDAQmx.h: the compiler never touches the card) and checks:

  1. every length on a pulse type's own grid plays as many steps as typed, a length between grid points plays as the
     NEAREST grid length, half-way goes up, and a length that rounds to zero steps is refused (Time2Tics rounds, since
     2026-12; it floored before);
  2. the amplitude table file (the second argument): the compiler's words equal the same arithmetic done here, a file
     that is not a table and a power above the file's top are refused with exit 2 and no RAW file, and without the
     argument the built-in conversion is used;
  3. --lab: every point of every <head>-manifest.json in a DDS day folder (e.g. Data/DDS Control/20261117) is compiled
     from the manifest's rows and compared with the -final.txt the lab's compiler wrote that day: byte for byte;
  4. --gui: Freq-Scan-GUI's model (ddsgui/ampword.py) gives the compiler's amplitude words for 400 random pulses, with
     the built-in conversion and with the table file;
  5. --gui: the GUI's played length (ddsgui/pulse.py played_length_ms) is the number of steps the compiler plays, for
     lengths on, between and exactly half-way between grid points (a square: the RF of the row the GUI writes, which
     is 2 us shorter than typed, see 6);
  6. --gui: Freq-Scan-GUI's timing model (ddsgui/ddstiming.py) gives, for every type it models (AFP, Blackman, square,
     CW, flat Blackman, chirped square, chirped flat Blackman, composite pi), the compiler's amplitude words at the
     microsecond they take effect and the block's length in words (the self-timing), lengths 1 us to 3 ms.

Flat Blackman (12) and chirped flat Blackman (14) play their typed length since version 20261204 (half and twice it
before): check 1 tests their refusal edges for that compiler, and check 3 finds lab files with these types compiled
by an older one different.

On Windows (no clang++): set CXX to a MinGW g++ (e.g. E:\\Qt\\Tools\\mingw730_32\\bin\\g++.exe, 32-bit like the lab's
build) and run with python; the script then builds with that instead.

x86_64, not arm64: the compiler computes tic counts and frequency words in long double, which is 80 bits on x86 (as in
the lab's MinGW build) and 64 on Apple silicon; an arm64 build differs from the lab's output in hundreds of words.
"""
import argparse, csv, glob, json, math, os, random, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(os.path.dirname(HERE), 'NewDDS2-Cooling2.0-Cal-V2')
EXAMPLE = os.path.join(os.path.dirname(HERE), 'amplitude_table.example.txt')


def amplitude_writes(lines):
    out, high = [], 0
    for line in lines:
        text = line.strip().strip('\x1a')
        if not text:
            continue
        value = int(text, 16)
        if value & 0xFF == 0x21:
            high = (value >> 8) & 0x0F
        elif value & 0xFF == 0x22:
            out.append((high << 8) | ((value >> 8) & 0xFF))
    return out


def bursts(words):
    out, cur = [], []
    for w in words:
        if w > 0:
            cur.append(w)
        elif cur:
            out.append(cur)
            cur = []
    if cur:
        out.append(cur)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--lab'); ap.add_argument('--gui')
    args = ap.parse_args()
    work = tempfile.mkdtemp()
    exe = os.path.join(work, 'calv2')
    sources = sorted(glob.glob(os.path.join(SRC, '*.cpp')))
    cxx = os.environ.get('CXX')
    if cxx:
        exe += '.exe'
        subprocess.check_call([cxx, '-I', os.path.join(HERE, 'stubs'), '-I', SRC, '-O2', '-w', '-o', exe] + sources)
    else:
        subprocess.check_call(['clang++', '-arch', 'x86_64', '-I', os.path.join(HERE, 'stubs'), '-I', SRC, '-O2', '-w', '-o', exe] + sources)

    def run(rows, extra=()):
        with open(os.path.join(work, 'pt'), 'w', newline='') as f:
            f.write('Cool\n')
            csv.writer(f, dialect='excel-tab').writerows(rows)
        raw = os.path.join(work, 'RAWpt')
        r = subprocess.run([exe, 'pt'] + list(extra), cwd=work, capture_output=True, text=True)
        words = open(raw).read().split('\n')[:-1] if (r.returncode == 0 and os.path.exists(raw)) else None
        return r.returncode, r.stdout, words

    # 1. lengths on the grid
    bad = []
    for code, grid, ks in ((3, 1, list(range(1, 301)) + [500, 710, 1000, 5000, 50000]), (2, 2, range(1, 501)), (1, 8, range(1, 401))):
        for k in ks:
            rc, out, raw = run([[56.6e6, 0.0, k*grid/1000.0, 0.4, code, 'x']])
            got = None if raw is None else (len(raw) - 18 if code == 3 else len(amplitude_writes(raw)) - (2 if code == 2 else 0))
            if got != k:
                bad.append((code, k, got))
    assert not bad, bad[:10]
    # between grid points: the nearest step, half-way up (tenths of a step, in us; step = grid us)
    bad = []
    for code, grid, ks in ((3, 1, (1, 2, 7, 50, 710)), (2, 2, (1, 2, 5, 60)), (1, 8, (1, 2, 5, 63))):
        for k in ks:
            for frac, extra in ((0.1, 0), (0.25, 0), (0.4, 0), (0.5, 1), (0.6, 1), (0.9, 1)):
                us = (k + frac) * grid
                rc, out, raw = run([[56.6e6, 0.0, us / 1000.0, 0.4, code, 'x']])
                got = None if raw is None else (len(raw) - 18 if code == 3 else len(amplitude_writes(raw)) - (2 if code == 2 else 0))
                if got != k + extra:
                    bad.append((code, us, got, k + extra))
    assert not bad, bad[:10]
    # too short: refused only when it rounds to zero steps (half a step: 4 us AFP, chirped square, chirped flat Blackman
    # and frequency-change square, 1 us flat Blackman and Blackman)
    for code, ok_us, no_us in ((1, 4.0, 3.9), (12, 1.0, 0.9), (2, 1.0, 0.9), (17, 1.0, 0.9), (13, 4.0, 3.9), (14, 4.0, 3.9), (16, 4.0, 3.9)):
        rc, out, raw = run([[56.6e6, 0.0, ok_us / 1000.0, 0.4, code, 'x']])
        assert rc == 0 and raw is not None, (code, ok_us, rc, out[-200:])
        rc, out, raw = run([[56.6e6, 0.0, no_us / 1000.0, 0.4, code, 'x']])
        assert rc != 0 and raw is None and 'length is below' in out, (code, no_us, rc, out[-200:])
    print('1. lengths: 1205 on the grid play as typed; between grid points the nearest, half-way up; below the half-step refused')

    # 2. the table file
    pts = []
    for line in open(EXAMPLE):
        t = line.split('#')[0].split()
        if len(t) == 2 and t[0] not in ('version', 'interpolation', 'rounding'):
            pts.append((float(t[0]), float(t[1])))
    U = [math.sqrt(p) for p, f in pts]; Y = [f for p, f in pts]

    def word(P):
        if not P > 0:
            return 0
        u = math.sqrt(P); jl, ju = 0, len(U) - 1
        if u >= U[ju]:
            return int(math.floor(4095.0*Y[ju] + 0.5))
        while ju - jl > 1:
            jm = (ju + jl) >> 1
            if u >= U[jm]:
                jl = jm
            else:
                ju = jm
        return int(math.floor(4095.0*(Y[jl] + (Y[ju] - Y[jl])*((u - U[jl])/(U[ju] - U[jl]))) + 0.5))
    random.seed(7)
    powers = [0.0, 1e-7, 0.0030546875, 0.01621810097, 0.4, 4.8, 5.18, 5.188000389] + [random.uniform(0, 5.188) for _ in range(150)] + [10**random.uniform(-6, -1.5) for _ in range(150)]
    rc, out, raw = run([[56.6e6, 0.0, 0.004, P, 3, 'sq'] for P in powers], [EXAMPLE])
    assert rc == 0 and 'Amplitude conversion: table file' in out, out[-300:]
    assert amplitude_writes(raw)[0::2] == [word(P) for P in powers]
    rc, out, raw = run([[56.6e6, 0.0, 0.004, 0.0030546875, 3, 'sq']])
    assert rc == 0 and 'built-in 2015 table' in out and amplitude_writes(raw)[0] == 40
    head = 'version 1\ninterpolation sqrt-linear\nrounding nearest\n'
    badfile = os.path.join(work, 'bad.txt')
    for text, needle in ((head + '0 0\n', 'fewer than 2'), ('rounding nearest\ninterpolation sqrt-linear\n0 0\n1 1\n', "'version 1' is missing"),
                         (head.replace('sqrt-linear', 'cubic') + '0 0\n1 1\n', 'not known'), (head + '0.001 0\n1 1\n', 'first point must be 0 0'),
                         (head + '0 0\n1 0.5\n0.5 0.7\n', 'must both rise'), (head + '0 0\n1 1.2\n', 'above 1'), (head + '0 0\n1 x\n', 'not a power')):
        open(badfile, 'w').write(text)
        rc, out, raw = run([[56.6e6, 0.0, 0.004, 0.1, 3, 'x']], [badfile])
        assert rc == 2 and raw is None and needle in out, (rc, out[-300:])
    open(badfile, 'w').write(head + '0 0\n1.0 0.5\n')
    rc, out, raw = run([[56.6e6, 0.0, 0.004, 2.0, 3, 'x']], [badfile])
    assert rc == 2 and raw is None and 'above the top of the power calibration table' in out
    rc, out, raw = run([[56.6e6, 0.0, 0.004, 0.1, 3, 'x']], [os.path.join(work, 'nofile.txt')])
    assert rc == 2 and raw is None and 'cannot open the file' in out
    print('2. amplitude table file: %d powers equal the arithmetic here; refusals exit 2 without a RAW file' % len(powers))

    # 3. the lab's compiled files
    if args.lab:
        total = exact = 0
        differ = []
        for mf in sorted(glob.glob(os.path.join(args.lab, '*-manifest.json')) + glob.glob(os.path.join(args.lab, 'playing*', '*-manifest.json'))):
            m = json.load(open(mf))
            if 'points' not in m:   # an HDAWG manifest: nothing for the DDS compiler
                continue
            for pt in m['points']:
                path = os.path.join(os.path.dirname(mf), pt['file'])
                if not os.path.isfile(path):
                    continue
                final = open(path, 'rb').read().rstrip(b'\x1a').decode().replace('\r\n', '\n').split('\n')
                if final[-1] == '':
                    final.pop()
                rc, out, raw = run(pt['rows'])
                total += 1
                if raw is not None and final[-len(raw):] == raw:
                    exact += 1
                else:
                    differ.append('%s %s: lengths %s ms' % (os.path.relpath(mf, args.lab), pt['file'],
                                                           sorted(set(r[2] for r in pt['rows']))))
        for line in differ:
            print('   DIFFERENT ' + line)
        assert total and exact == total, (exact, total)
        print('3. the lab\'s compiled files in %s: %d points compiled from their manifest rows, all byte-identical' % (args.lab, total))

    # 4. the GUI's model
    if args.gui:
        sys.path.insert(0, args.gui)
        from ddsgui import ampword as aw
        random.seed(11)
        rows = []
        for i in range(400):
            code = random.choice((1, 2, 2, 3))
            L = {1: random.choice((3.0, 1.0, 0.504, 0.2)), 2: random.choice((0.12, 0.36, 0.96, 0.05, 0.034)), 3: random.choice((0.004, 0.05, 0.007))}[code]
            P = random.choice((random.uniform(0.0, 5.188), 10**random.uniform(-5, -1.3), random.uniform(0.01, 0.5)))
            rows.append([56.6e6, 0.0, L, P, code, 'p%d' % i])
        table = aw.load_table(EXAMPLE)
        for extra, tab in (([EXAMPLE], table), ([], None)):
            rc, out, raw = run(rows, extra)
            expected = []
            for r in rows:
                w = aw.pulse_words(r[4], r[2], r[3], tab)
                expected += bursts(w[:1] if r[4] == 3 else w)
            assert bursts(amplitude_writes(raw)) == expected
        print('4. Freq-Scan-GUI ddsgui/ampword.py: 400 random pulses, the compiler\'s amplitude words with the built-in conversion and with the table file')
        # 5. lengths off the grid: the GUI's played length (ddsgui/pulse.py, what it shows, writes into duration scans
        # and records) is the length the compiler plays, step for step. A square is written 2 us shorter than typed
        # (ddstiming.file_length_ms): its steps plus the end marker's 2 us are the length typed.
        from ddsgui import pulse as gp
        from ddsgui import ddstiming as dt
        grid_us = {1: 8.0, 2: 2.0, 3: 1.0}
        lengths = []
        for code in (1, 2, 3):
            g = grid_us[code]
            lengths += [(code, (k + f) * g) for k in (1, 3, 15, 88) for f in (0.0, 0.25, 0.4999, 0.5, 0.5001, 0.75)]
            lengths += [(code, random.uniform(0.6 * g, 400 * g)) for _ in range(25)]
        lengths += [(1, 710.0), (1, 700.0), (2, 47.0), (2, 101.0)]
        bad = []
        for code, us in lengths:
            if code == 3 and us < 2.5:     # typed below the shortest square (the end marker alone): refused by the GUI
                continue
            file_ms = dt.file_length_ms(code, us / 1000.0)
            rc, out, raw = run([[56.6e6, 0.0, file_ms, 0.4, code, 'x']])
            got = None if raw is None else (len(raw) - 18 if code == 3 else len(amplitude_writes(raw)) - (2 if code == 2 else 0))
            want = aw.steps(code, file_ms)
            rf_steps = got + dt.SQUARE_END_US if (code == 3 and got is not None) else got
            shown = gp.played_length_ms(code, us / 1000.0)
            if got != want or rf_steps is None or abs(shown - rf_steps * grid_us[code] / 1000.0) > 1e-12:
                bad.append((code, us, got, want, shown))
        assert not bad, bad[:10]
        print('5. Freq-Scan-GUI played lengths: %d lengths on and off the grid play the steps the GUI shows' % len(lengths))

        # 6. the GUI's timing model, word for word: every amplitude change (the microsecond after the trigger it takes
        # effect, the word) and the block's length, for every type it models; the compiler's version line says which
        # flat Blackman it has
        version = int(re.search(r'version (\d{8})', run([[56.6e6, 0.0, 0.1, 0.4, 2, 'x']])[1]).group(1))

        def decoded(lines):
            # (amplitude changes [(us, word)], words) of the first block; a register load takes effect on the next
            # IOUPDATE word, bit 26 (the self-timing mask) is low on the block's last word
            regs, pending, out, amp = {}, {}, [], 0
            for t, line in enumerate(l for l in lines if l.strip().strip('\x1a')):
                w = int(line.strip().strip('\x1a'), 16)
                addr, data, io = w & 0x3F, (w >> 8) & 0xFF, (w >> 16) & 3
                if io in (1, 2):
                    pending[addr] = data
                if io == 2:
                    regs.update(pending)
                    pending = {}
                now = ((regs.get(0x21, 0) & 0x0F) << 8) | regs.get(0x22, 0)
                if now != amp:
                    out.append((t, now))
                    amp = now
                if not (w >> 26) & 1:
                    return out, t + 1
            return out, None

        def modelled(m, P):
            out, amp = [], 0
            for t, weight in m['updates']:
                now = aw.BUILTIN.word(P * weight * weight) if weight > 1e-9 else 0
                if now != amp:
                    out.append((t, now))
                    amp = now
            return out

        random.seed(13)
        bad, n = [], 0
        for code in dt.MODELLED:
            hsr = {1: 5e4, 13: 1e4, 14: 1e4}.get(code, 0.25)   # a chirp rate where one is used
            lengths = [1, 1.5, 2, 2.5, 3, 4, 6, 7, 8, 10, 12, 16, 19.9, 20, 24, 32, 40, 48, 64, 80, 120, 700, 3000]
            lengths += [round(random.uniform(1, 1500), 3) for _ in range(25)]
            for us in lengths:
                P = round(random.uniform(0.02, 1.3 if code == 22 else 5.0), 4)   # a composite pi plays 3.88 x P
                m = dt.play(code, us / 1000.0, version)
                rc, out, raw = run([[56.6e6, hsr, m['file_ms'], P, code, 'x']])
                if raw is None:
                    continue   # rounds to zero steps: refused (check 1)
                changes, words = decoded(raw)
                n += 1
                if changes != modelled(m, P) or words != m['words']:
                    bad.append((code, us, P, words, m['words'], changes[:4], modelled(m, P)[:4]))
        assert not bad, bad[:5]
        print('6. Freq-Scan-GUI ddsgui/ddstiming.py (compiler version %d): %d rows of %d types, every amplitude change and block length as the compiler plays it'
              % (version, n, len(dt.MODELLED)))
    shutil.rmtree(work, ignore_errors=True)
    print('MAC CHECK OK')


if __name__ == '__main__':
    main()
