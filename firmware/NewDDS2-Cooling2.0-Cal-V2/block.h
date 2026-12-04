/*
 * block.h
 *
 * 2026-12 (VERSION 20261205): pulse blocks with ONE timing for every type built here.
 *
 *   word 0              the trigger (the first word of the block)
 *   words 0 .. 23       setup: frequency, control, phase, and the first step's amplitude, loaded, not yet output
 *   word 24 = LEAD      IOUPDATE: the RF starts here, at the first step's amplitude
 *   words 25 .. 24+L    the steps; each step's last two words load the next step's amplitude and update
 *   word 24+L           IOUPDATE with amplitude 0: the RF stops. The RF lasts exactly L us (L = the typed
 *                       length on the type's grid)
 *   word 24+L+1         the self-timing mask goes low on this word: the block is LEAD + L + LAG words
 *
 * So for every type built here: trigger -> RF = 24 us, RF = L, RF end -> self-timing low = 2 us. (CW, type 9,
 * has no end: its block is LEAD + L words, RF from word 24 to the block's end and on through the next row's
 * setup until that row's RF starts.)
 *
 * Each step holds the AVERAGE of the envelope over the step (closed-form integrals), so the pulse area is
 * exactly that of the continuous envelope whatever the step layout. Step lengths: 2 us (Blackman and the
 * flat types' edges, the two amplitude words), the flat middle and a square one hold.
 *
 * The registers loaded are the ones the earlier classes (PConstant, PBlackman, PFlatBlackman) load, with the
 * same values: single-tone mode, accumulators not cleared (phase-continuous from pulse to pulse at one
 * frequency), the frequency, and the phase offset. Only the timing and the amplitude samples differ.
 *
 * Types built here (NewDDS.cpp):
 *   2   Blackman                 L on a 2 us grid, 2 us steps; HSR column = phase (units of pi)
 *   3   square / two photon      L on a 1 us grid, at least 2 us; HSR column = phase
 *   9   CW                       as 3 with no end, at least 1 us
 *   12  flat Blackman            L on a 2 us grid; Blackman edges of L/4 each (on the 2 us grid); HSR = phase
 *   18  flat top, Blackman edges L on a 1 us grid; HSR column = the edge length in us (rounded to 2 us);
 *                                phase 0
 *   19  flat top, Hann edges     as 18 with raised-cosine (sin^2) edges
 */

#ifndef BLOCK_H_
#define BLOCK_H_

#include <vector>
#include <math.h>
// (pulse.h is included by NewDDS.cpp just before this file: its guard does not cover all of it)

const unsigned int BLOCK_LEAD = 24;      // word of the RF-start IOUPDATE, counted from the trigger
const unsigned int BLOCK_LAG = 2;        // RF off on word LEAD + L, self-timing low on word LEAD + L + 1
const unsigned int BLOCK_TIC_WORDS = 40; // words per tic when the block is packed (a tic holds up to 41)

// Envelope shapes
const int ENV_SQUARE = 0;         // 1 over [0, L]
const int ENV_BLACKMAN = 1;       // the Blackman window over [0, L]
const int ENV_FLAT_BLACKMAN = 2;  // rising half-Blackman over [0, E], 1, falling half over [L - E, L]
const int ENV_FLAT_HANN = 3;      // the same with raised-cosine (sin^2) halves

// A length in whole grid steps, nearest, halves up (as Time2Tics).
inline unsigned long BlockSteps(double us, double grid_us)
    {
    if (!(us > 0.0))
	return 0;
    return (unsigned long) floor(us / grid_us + 0.5 + 1e-6);
    }

// Integral over x in [x0, x1] of the Blackman window 0.42 - 0.5 cos(2 pi x) + 0.08 cos(4 pi x), and of the Hann
// window 0.5 - 0.5 cos(2 pi x).
inline double BlackmanIntegral(double x0, double x1)
    {
    const double pi = 3.14159265358979323846;
    return 0.42 * (x1 - x0) - 0.5 / (2.0 * pi) * (sin(2.0 * pi * x1) - sin(2.0 * pi * x0))
	    + 0.08 / (4.0 * pi) * (sin(4.0 * pi * x1) - sin(4.0 * pi * x0));
    }

inline double HannIntegral(double x0, double x1)
    {
    const double pi = 3.14159265358979323846;
    return 0.5 * (x1 - x0) - 0.5 / (2.0 * pi) * (sin(2.0 * pi * x1) - sin(2.0 * pi * x0));
    }

// The integral of an envelope over [t0, t1] (us), as a fraction of the peak times us.
inline double EnvelopeIntegral(int shape, double L, double E, double t0, double t1)
    {
    if (t1 <= t0)
	return 0.0;
    if (shape == ENV_SQUARE || ((shape == ENV_FLAT_BLACKMAN || shape == ENV_FLAT_HANN) && !(E > 0.0)))
	return t1 - t0;
    if (shape == ENV_BLACKMAN)
	return L * BlackmanIntegral(t0 / L, t1 / L);
    // flat types: edges are halves of a window 2E long
    double total = 0.0;
    double a, b;
    a = t0 > 0.0 ? t0 : 0.0;
    b = t1 < E ? t1 : E;
    if (b > a)
	total += 2.0 * E * (shape == ENV_FLAT_BLACKMAN ? BlackmanIntegral(a / (2.0 * E), b / (2.0 * E))
		: HannIntegral(a / (2.0 * E), b / (2.0 * E)));
    a = t0 > E ? t0 : E;
    b = t1 < L - E ? t1 : L - E;
    if (b > a)
	total += b - a;
    a = t0 > L - E ? t0 : L - E;
    b = t1 < L ? t1 : L;
    if (b > a)
	{
	double x0 = 0.5 + (a - (L - E)) / (2.0 * E), x1 = 0.5 + (b - (L - E)) / (2.0 * E);
	total += 2.0 * E * (shape == ENV_FLAT_BLACKMAN ? BlackmanIntegral(x0, x1) : HannIntegral(x0, x1));
	}
    return total;
    }

// The step boundaries (us from the RF start, 0 .. L) for a shape: 2 us steps where the envelope changes, one hold
// where it is flat. A flat middle of 1 us joins the last rising step (3 us), so every step but a CW's has the two
// words its successor's amplitude needs.
inline std::vector<unsigned long> BlockBounds(int shape, unsigned long L, unsigned long E)
    {
    std::vector<unsigned long> b;
    b.push_back(0);
    if (shape == ENV_SQUARE || ((shape == ENV_FLAT_BLACKMAN || shape == ENV_FLAT_HANN) && E == 0))
	{
	b.push_back(L);
	return b;
	}
    if (shape == ENV_BLACKMAN)
	{
	for (unsigned long t = 2; t <= L; t += 2)
	    b.push_back(t);
	return b;
	}
    unsigned long flat = L - 2 * E;
    for (unsigned long t = 2; t <= E; t += 2)
	b.push_back(t);
    if (flat == 1)
	b.back() += 1;
    else if (flat > 1)
	b.push_back(E + flat);
    for (unsigned long t = L - E + 2; t <= L; t += 2)
	b.push_back(t);
    return b;
    }

// The words of one block (see the top of this file). power is the typed power in W (the peak); cw: no end.
inline std::vector<DDSIOWord> BlockWords(int shape, unsigned long L, unsigned long E, double freq, double phase,
	double power, bool cw)
    {
    AD9852Reg reg;
    reg.CtrlReg.OSKEn = 1; //  enable amplitude control
    reg.CtrlReg.OSKInt = 0;
    reg.CtrlReg.IOUpClk = 0;
    reg.CtrlReg.Mode[0] = 0;
    reg.CtrlReg.Mode[1] = 0;
    reg.CtrlReg.Mode[2] = 0; // single tone
    reg.CtrlReg.PLLMult = REFMULT;
    reg.CtrlReg.PLLRange = 1;
    reg.CtrlReg.ClrAcc1 = 0; // do not reset the accumulators: phase-continuous at one frequency
    reg.CtrlReg.ClrAcc = 0;
    reg.UpdateCtrlReg();
    reg.SetFreq1(Hz2FreqWord(freq));
    reg.SetPhaseAdj1(Phase2PhaseWord(phase));
    AD9852Raw raw = reg.Raw();

    std::vector<unsigned long> bounds = BlockBounds(shape, L, E);
    std::vector<unsigned char> hi, lo; // amplitude words of the steps, then 0 for the RF stop
    for (unsigned long k = 0; k + 1 < bounds.size(); k++)
	{
	double t0 = (double) bounds[k], t1 = (double) bounds[k + 1];
	double mean = EnvelopeIntegral(shape, (double) L, (double) E, t0, t1) / (t1 - t0);
	AD9852Reg amp;
	amp.SetOSKMult(Pow2AmpWord(power * mean * mean)); // power is amplitude squared
	hi.push_back(amp.Raw().data[0x21]);
	lo.push_back(amp.Raw().data[0x22]);
	}
    hi.push_back(0);
    lo.push_back(0);

    std::vector<DDSIOWord> w;
    const unsigned char setup[] = {0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x1D, 0x1E, 0x1F, 0x20, 0x00, 0x01};
    for (unsigned int ii = 0; ii < sizeof(setup); ii++)
	w.push_back(DDSIOWord(DIP, IOLOAD, 0, setup[ii], raw.data[setup[ii]], w.size(), 1));
    while (w.size() < BLOCK_LEAD - 1)
	w.push_back(DDSIOWord(DIP, IOLOAD, 0, 0x23, 0, w.size(), 1)); // the no-op the setups have always used
    w.push_back(DDSIOWord(DIP, IOLOAD, 0, 0x21, hi[0], w.size(), 1));
    w.push_back(DDSIOWord(DIP, IOUPDATE, 0, 0x22, lo[0], w.size(), 1)); // word LEAD: RF on
    for (unsigned long k = 0; k + 1 < bounds.size(); k++)
	{
	unsigned long width = bounds[k + 1] - bounds[k];
	bool last = (k + 2 == bounds.size());
	if (cw && last)
	    {
	    for (unsigned long jj = 1; jj < width; jj++) // block = LEAD + L words, no stop
		w.push_back(DDSIOWord(DIP, IOLOAD, 0, 0x23, 0, w.size(), 1));
	    return w;
	    }
	for (unsigned long jj = 2; jj < width; jj++)
	    w.push_back(DDSIOWord(DIP, IOLOAD, 0, 0x23, 0, w.size(), 1));
	w.push_back(DDSIOWord(DIP, IOLOAD, 0, 0x21, hi[k + 1], w.size(), 1));
	w.push_back(DDSIOWord(DIP, IOUPDATE, 0, 0x22, lo[k + 1], w.size(), 1)); // word LEAD + bounds[k+1]
	}
    w.push_back(DDSIOWord(DIP, IOLOAD, 0, 0x23, 0, w.size(), 0)); // word LEAD + L + 1: self-timing low
    return w;
    }

// A block as a Pulse: the words packed BLOCK_TIC_WORDS to a tic (the tics are only storage; the words play one
// per us in order).
class PBlock: public Pulse
    {
public:
    PBlock(const std::vector<DDSIOWord> & words) :
	Pulse((unsigned long) ((words.size() + BLOCK_TIC_WORDS - 1) / BLOCK_TIC_WORDS))
	{
	ios = 0;
	for (unsigned long t = 0; t < tics; t++)
	    {
	    unsigned long first = t * BLOCK_TIC_WORDS;
	    unsigned long n = words.size() - first < BLOCK_TIC_WORDS ? words.size() - first : BLOCK_TIC_WORDS;
	    for (unsigned long jj = 0; jj < n; jj++)
		writep[t].Words[jj] = words[first + jj];
	    writep[t].changes = (unsigned char) n;
	    ios += n;
	    }
	}
    };

#endif /* BLOCK_H_ */
