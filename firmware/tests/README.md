# Checks of the pulse compiler off the lab PC

`mac_check.py` builds `firmware/NewDDS2-Cooling2.0-Cal-V2` on a Mac and checks it; its docstring
says what and how. `stubs/` holds stand-ins for `windows.h`, `dos.h`, `conio.h` and `NIDAQmx.h`:
the compiler only reads a pulse file and writes a RAW file, it never calls the card.

    python3 firmware/tests/mac_check.py --lab "<Data>/DDS Control/20261117" --gui "<Freq-Scan-GUI>"

On Windows set `CXX` to a MinGW g++ (32-bit, like the lab's build) and put its bin folder on PATH,
e.g. `CXX=E:/Qt/Tools/mingw730_32/bin/g++.exe python firmware/tests/mac_check.py` (checks 1 and 2
need no data). On Linux `CXX=g++` works the same way (x86_64, 80-bit long double). Check 1 includes the
nearest-grid rounding of `Time2Tics` (2026-12): between grid points the nearest step, half-way up, below
the half-step refused. Checks 4 - 6 need `--gui`: check 6 compares Freq-Scan-GUI's timing model
(`ddsgui/ddstiming.py`) with the compiler word for word, for every type the GUI models, using the version
the compiler prints (types 12 and 14 changed length in version 20261204). Check 3 reports a lab file
with type 12 or 14 compiled by an older exe as different: that is the 2026-12 fix, not a fault.

On a Mac it needs clang++ and Rosetta (the build is x86_64 on purpose). This checks the source. The exe the lab
runs is built with MinGW on Windows: after a rebuild there, compare its RAW output with the
previous exe's on the same pulse file (`fc /b`) before using it.
