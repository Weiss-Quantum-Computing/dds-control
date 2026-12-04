# DDS Control — Context Briefing for Claude

Paste or reference this file at the start of a Claude Code session before
working on this project. It summarizes what the software does, what's
already been fixed and verified, what's still open, and the lab-specific
quirks that aren't obvious from reading the code cold.

Repo: https://github.com/Weiss-Quantum-Computing/dds-control (public)

**Deprecated parts (2026-11-02) - do not update them.** The scan scripts the DDS
control GUI (Freq-Scan-GUI) replaces (Freqscan, Freqscan2, Freqscan-RF, Powerscan,
Powerscan-RF, Phasescan, Phasescan-RF, Rabi, Rabi-RF, Coolscan, Cool_Cal) and every
`batch/*.bat` are deprecated: the lab runs those scans from the GUI, so a change
to that behaviour goes into Freq-Scan-GUI. Still maintained here: `firmware/`
(the GUI runs the Cal-V2 compiler and the two run programs; the scripts below use
the Cal compiler), `batch/reset`, and DDSaddress / DDSarb / DDScool / DDSpostcool /
`scripts/hardware/AddressingSearch.py` (CameraGui's addressing, arbitrary-pulse and
cooling modes read their output files). The README's status table is the list.

## What this is

Control software for a homemade DDS (Direct Digital Synthesis) source
driving microwave/RF pulse sequences for a cesium-133 atomic-physics
experiment (laser-cooled atoms in an optical lattice; hyperfine-manifold
state manipulation via an AD9852 DDS through a National Instruments
PCIe-6536 digital I/O card). See `README.md` for the full architecture
diagram and repo layout — read that first for the pipeline shape
(Python generators → C++ pulse compiler → batch concatenation → C++ run
program → hardware).

Three layers, three skill domains: Python 2 pulse-sequence generators
(`scripts/`), C++ pulse compilers and the hardware-facing run program
(`firmware/`, built with MinGW GCC via Eclipse CDT on Windows), and DOS
batch orchestration (`batch/`) that glues them together. The lab machine
is Windows (7, at last check), and all paths in the batch files and some
scripts are hardcoded to `C:\Users\Yang\Documents\Data\DDScontrol\`.

## Fixes already applied — know these before touching the C++

**1. O(n²) → O(n) pulse-train assembly bug (the big one).**
`firmware/NewDDS2-Cooling2.0-Cal/pulse.h` and the `-Cal-V2` twin had a
`Pulse::operator+` that reallocated and copied the *entire* accumulated
pulse train on every single pulse added — building an N-pulse sequence
did O(N²) work. For long cooling sequences (or per-point cooling scans)
this made compiles take minutes. Fixed by adding a `capacity` member and
an `Append(const Pulse & seg)` method that grows the buffer with
amortized doubling (like `std::vector`), and changing every call site in
`NewDDS.cpp`'s main pulse-building loop from `pulse = (pulse + X) + Y;`
to `pulse.Append(X); pulse.Append(Y);`. `operator+`/`operator=`/`operator*`
are untouched, just unused in the hot path now. **Both `Cal` and `Cal-V2`
have this fix; verify any new/legacy compiler variant you touch doesn't
still have the old pattern** (`grep -n "pulse = (pulse" NewDDS.cpp` should
only hit commented-out lines).

**2. `FIFOCLOCK` constant mismatch caused a real, near-miss bug.**
`DDSconstants.h` defines the DDS update-clock rate used to convert pulse
durations to tic counts (`Time2Tics`). At one point the `Cal` project had
`500000.0` while `Cal-V2` and the actual deployed/hardware-matching value
was `1000000.0` — a factor-of-2 tic-count mismatch that produced a
*different but still well-formed* RAW output (caught via `fc /b` binary
diff against the previously-deployed exe, not by any compile error).
**This is why every compiler change here gets verified by a binary diff
against the previously-trusted exe on the same input file before
deployment** — a silent constant mismatch will not throw an error, it
will just quietly detune every pulse.

**3. `endl` → `'\n'` in the RAW-file write loop.** `endl` flushes the
stream on every line; with pulse trains now in the hundreds of thousands
of lines (after fix #1 made larger sequences practical), that flush storm
was adding ~4 seconds per compile for no reason. Also removed a
per-pulse `cout << "Reading pulse " << num` debug line that was similarly
expensive at scale. **Caveat: this second cosmetic edit was applied to
the Mac-side source but may not yet be present in whatever `.cpp` a lab
PC last built from** — check `grep -c 'Reading pulse.*num' NewDDS.cpp`
before assuming it's applied.

**4. Amplitude table file, `Time2Tics` and `RR2Word` margins (2026-11, Cal-V2 only).** See the
README's "The amplitude table". What to know before touching it:
- `Pow2AmpWord` has two paths. No second argument: the built-in 2015 table, word for word as
  before (cubic pieces against power, floor). A table file: `AmpWordFromTable` (straight
  lines against sqrt(power), nearest word). Keep the first path bit-identical; the lab decides
  when a table file goes in, because every pi power has to be measured again then.
- Freq-Scan-GUI's `ddsgui/ampword.py` is the same arithmetic in Python and `parse_table` there
  refuses what `LoadAmpTable` refuses, with the same messages. Change the two together and run
  `python3 firmware/tests/mac_check.py --lab <DDS day folder> --gui <Freq-Scan-GUI>`.
- **The compiler can be built and run on the Mac** (`firmware/tests/`): x86_64 only - the tic
  and frequency-word arithmetic is in long double, 80 bits on x86 as under MinGW and 64 bits on
  Apple silicon, where the output differs in hundreds of words. With the `RR2Word` margin the
  x86_64 build equals the lab's compiled output byte for byte (71 point files of 2026-11-17).
- 2026-12: `Time2Tics` now ROUNDS to the nearest tic, halves up (`floor(x + 0.5 + 1e-6)`), so a typed
  length plays as the nearest grid length. PStar's allocation became `1+4*Time2Tics(4*length)` so
  its four parts of `ticsPart` cannot overrun the array (with rounding 4*round(y) can exceed
  round(4y)); the row checks in `BadPulseRow` refuse only lengths that round to zero steps.
  `RR2Word` (ramp clock register) stays floored with its margin: it is a register count, not a length.
  Anything that allocates `Time2Tics(k*length)` and indexes with a separately computed count must
  use the same expression for both.
- 2026-12 (VERSION 20261204): `PFlatBlackman` allocates `Time2Tics(4*length)` tics (was 2*length: it
  played half the typed length) and `PChirpedFlatBlackman` `Time2Tics(length)` (was 2*length: twice it);
  `BadPulseRow`'s zero-step refusals follow (1 us and 4 us). Freq-Scan-GUI parses the version line the
  compiler prints first (`ddsgui/output.py compiler_version`) and refuses types 12 / 14 below 20261204,
  so bump `VERSION` with any change to what a type plays, and keep `ddsgui/ddstiming.py` (the GUI's
  word-for-word model of every block's amplitude changes and length) in step: mac_check check 6
  compares the two.
- 2026-12 (VERSION 20261205): `block.h` builds types 2, 3, 9, 12 and the new 18 / 19 (flat tops, HSR =
  edge in us) as fixed-lead blocks: RF-start update on word 24, RF stop on word 24 + L, self-timing low
  on word 24 + L + 1; steps hold the envelope's average (closed-form integrals); `PBlock` packs the
  words 40 to a tic (a tic is only storage). `pulse.h`'s include guard does not cover the whole file,
  so `block.h` does not include it: `NewDDS.cpp` includes `pulse.h` just before `block.h`. mac_check
  check 7 is a Python mirror of `block.h` compared word for word; checks 4-6 skip these four types
  until Freq-Scan-GUI's `ddstiming.py` / `ampword.py` follow. Every other type's RAW output is
  byte-identical to 20261204 (checked 4 Dec 2026 against an exe built from c1b573a, 159 rows + a
  60-row mixed file). Next stage: AFP / chirps / composite onto the same lead, with the chirp step
  computed for the steps' real length (today `length/(tics-1)` against 8 us: the sweep falls short).
- Floors of computed values are fragile here: `floor(tic * INTCLOCK - 1)` gave 298 or 299
  depending on the compiler, and `floor(seconds * FIFOCLOCK / 8)` lost a tic for a third of the
  lengths typed on the grid. Add a margin before a floor of something that should be whole.
- The Cal project has none of this, on purpose (checked 2026-11-18): the Cal exe is called only by
  DDSaddress / DDSarb / DDScool / DDSpostcool, whose files the camera program reads only in its
  sort / sequence / addressing modes (cases 7, 19, 35 in CameraGUI_V3 panel.cpp), and every
  camera record of November 2026 is case 3, where the DDS GUI plays everything through Cal-V2.
  If those modes come back: Cal's conversions.cpp / conversions.h are identical to Cal-V2's at
  ebabbaf, so copy the two files over and repeat the three edits in NewDDS.cpp (the second
  argument, LoadAmpTable, `AmpTableTop()` in BadPulseRow) - do not copy NewDDS.cpp or pulse.h,
  which differ (pulse types 12-17). The scripts would also have to pass the table file.
- The RF chain is compiled by the same exe, so it follows the built-in (microwave) table unless
  `amplitude_table_RF.txt` is put in place; `firmware/amplitude_table_RF.example.txt` and the
  D1 - D3 bench sequences (Data/DDS amplitude tests) are the way to a measured one.

## Deployment / build gotchas (Windows + Eclipse CDT + MinGW)

- **Eclipse project names now match the folder names** (Oct 2026). The run
  program `NewDDS2-Cooling2.0` and the compiler `NewDDS2-Cooling2.0-Cal` were
  both named `NewDDS2` and both built `NewDDS2.exe` (review G2-12.1); each
  project now builds `<folder>.exe`, no rename. Re-import the two folders in
  an Eclipse workspace that still lists them as `NewDDS2`.
- **Requires NI-DAQmx (ANSI C Dev SDK)** installed at
  `C:\Program Files\National Instruments\NI-DAQ\DAQmx ANSI C Dev\` — both
  `include/` and `lib/msvc/` are referenced in the `.cproject` files.
  Not bundled in this repo.
- **libxl headers were removed** from the compiler folders for public-repo
  licensing reasons (see `LIBXL_HEADERS_REMOVED.txt` in the affected
  folders) — they're only needed by the disabled `USE_EXCEL` path in
  `getpulse.cpp`, so the normal text-file build is unaffected.
- **Mac→Windows file transfer via non-native-filesystem drives (FAT32/
  exFAT USB sticks) creates `._<filename>` AppleDouble shadow files.**
  These get auto-added as bogus extra source files by Eclipse and produce
  bizarre "stray byte" / "'Mac' does not name a type" compile errors that
  look nothing like a real code problem. Fix: delete all `._*` files
  (`find ... -name '._*' -delete` on Mac, `del /S ._*.*` on Windows)
  before importing/building. This bit us once already — if you see
  garbage compiler errors mentioning a file named `._something.cpp`,
  this is almost certainly why.
- **Verification discipline for any compiler change:** build old vs new
  exe, run both on the *same* input pulse file, `fc /b` the two `RAW*`
  outputs — must report "no differences." Only then deploy. This has
  already caught one real bug (the FIFOCLOCK mismatch above); don't skip
  it for a change that "should" be a no-op.
- **The exes here never touch hardware directly.** The `Cal`/`Cal-V2`
  compilers only read a pulse-definition text file and write a `RAW*`
  file — `IO()` (the DAQmx call) is commented out in that code path. All
  binary-diff testing above is zero-risk to run repeatedly. Only
  `NewDDS2-Cooling2.0.exe` (the run program, launched by `stepDDS.bat`)
  actually writes to the DAQ card.

## Pipeline / batch-file conventions worth knowing

- `stepDDS_cal3-V2.bat`, `stepDDS_coolscan.bat`, etc. take a *compile
  list* (plain filenames, no extension) — NOT the `.lst` *run list*
  (which has `-final.txt` suffixes and repeat counts). Feeding a bat the
  wrong list either does nothing useful or, worse, tries to compile/
  delete files it shouldn't. `stepDDS_coolscan.bat` now has guards against
  this (rejects `.lst` arguments, skips any token with a file extension).
- Final pulse-sequence files are assembled as
  `reset + RAWCool + RAWGate + RAW<point>` (DOS `copy` concatenation) —
  `RAWCool`/`RAWGate` come from a *separate*, earlier precompile step
  (`Cool_Cal.py`), so a scan's cooling block is only as current as the
  last time that script ran. `Coolscan.py` (added in this project) breaks
  from this pattern deliberately: it compiles a complete cooling+detection
  block per scan point so a stale shared `RAWCool` can never leak in.
- Every pulse block ends with an end-marker (`pend`/`pend2`/`pendC`) that
  drops the DDS's self-timing mask, halting FIFO playback until the next
  external trigger. This is why triggers and pulses must correspond 1:1,
  and why a spurious extra trigger during an idle (low-duty-cycle)
  window can desync the whole sequence — long/high-duty-cycle sequences
  (like full cooling trains) are comparatively self-correcting because a
  stray trigger mostly lands *during* a pulse (where it's absorbed) rather
  than in idle time.
- All the Python generator scripts are Python 2 (print statements,
  `xrange`, mutable `range()` objects) and run on the lab Windows machine,
  not this Mac — treat "does it run" as "does it look right by inspection
  and dry-run simulation," not "did I execute it for real."

## Licensing status across the `Weiss-Quantum-Computing` org

MIT (2026, "Weiss Quantum Computing") has been added to: `dds-control`,
`Data-Analysis`, `Daily-file-creation`, `Freq-Scan-GUI`,
`Dipole-Coil-Noise-Calculations`, `Two_Photon_Transition`, `Cluster`.
`.github` already had it (2024, correct holder) — untouched.

**`CameraGui`** was transferred into the org from a personal account and
bundles genuine proprietary vendor SDK files (National Instruments
NI-DAQmx/NI-FPGA headers, and the Photometrics/Roper/Princeton PVCAM
camera SDK — all "All Rights Reserved"). It now has MIT +
`THIRD_PARTY_NOTICES.md` carving those files out, **and the repo has been
made private** specifically because of that bundled proprietary content
(public redistribution of vendor "all rights reserved" SDK headers is the
actual concern, not just a license-text mismatch). If you ever want it
public again, the vendor files need to come out first (replace with a
"install the NI-DAQmx / PVCAM SDK yourself" note in the README, same
pattern as the libxl removal in this repo).

**Open items, not yet resolved:**
- `WeissQCKicad` — MIT license's copyright holder currently reads
  "maadehaan" (personal name) instead of "Weiss Quantum Computing" — the
  rest of the org's repos say the latter. Needs a one-line fix if you
  want consistency.
- `DMD-Control-Software` — currently CC0 1.0 (public domain), not MIT.
  Deliberately left alone since CC0 is *more* permissive than MIT, so
  overwriting it would add restrictions the original author may not have
  intended. Needs a decision, not an automatic overwrite.
- `Peng-s-Files` — contains 4 `.zip` archives whose contents haven't been
  audited (can't inspect archive contents via the GitHub API without
  downloading). Filenames suggest the group's own control-software
  projects, but this hasn't been confirmed. Don't license-stamp or assume
  clean without checking, given the CameraGui precedent.

## General working style notes for this project

- This is real, actively-used lab hardware — treat "does the file
  compile/parse" and "does it touch hardware" as separate risk
  categories, and say explicitly which one any given check covers.
- Physics/calibration constants embedded in the Python scripts
  (transition frequencies, sideband offsets, pulse powers) are
  hand-tuned and dated by the actual experimenters — never "fix" or
  "simplify" these without being asked; they're not arbitrary.
- When in doubt about which of several similarly-named script/exe
  variants is "the current one," check file dates and cross-reference
  which `.bat`/`.py` actually invokes it — this codebase has ~15 years of
  copy-paste lineage (`Freqscan.py`, `Freqscan2.py`, `-RF` variants,
  `- Copy - <date>` files) and the newest-looking name is not always the
  one in active use.
