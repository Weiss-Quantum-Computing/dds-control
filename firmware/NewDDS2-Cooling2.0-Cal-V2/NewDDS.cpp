/*     pulse.cpp
	pulse class and related definitions
	Current version: 3.0  uses gcc compiler (MinGW version).
	Last modified 20100804
	*/

//
/* TODO: Pulse types
 *	1.	Write pulse variants
 *		f.	Pi* pulse (series of Blackmans)
 */
/* TODO: Some tidying up:
 * 	1.	add "const" identifiers in function calls where appropriate.
 * 	2.	Error trapping throughout
 */
/*
 * TODO: interface
 * 	1.	(done!) Use tab-delimited text files instead of excel files
 * 	2.	(done!) Specify file name on command line.
 */


#include <stdio.h>
#include <math.h>
#include <iostream>
#include <fstream>
#include <iomanip>
#include <string>
#include <windows.h>
#include <NIDAQmx.h>
#include <time.h>
#include <dos.h>
#include <conio.h>
using namespace std;

#include "DDSconstants.h" // some macros defining math and DDS constants
#include "conversions.h"  // some utility functions
#include "ad9852data.h"   // definitions of the AD9852-related classes
#include "pulse.h"
#include "block.h"        // fixed-lead blocks (2026-12): types 2, 3, 9, 12, 18, 19        // definitions of pulse classes
#include "NI-PCIe-6536.h" // IO functions for PCIe-6536 card
#include "getpulse.h"     // Read pulse data from a file
#define DATAFILE "DATA.TXT" //human readable file
#define DEBUGFILE "debug.txt" // file to dump some debug info
#include "time.h"

// Exit code when the pulse file is refused (nothing compiled, no RAW file left behind).
const int REFUSED = 2;

// Why a pulse row cannot be compiled faithfully, or 0 if it can. main() checks every row
// before compiling anything: these rows used to compile into a wrong but well-formed RAW
// file with exit code 0 (review 2026-10-15).
static const char * BadPulseRow(const int type, const double length, const double wait,
	const double power)
    {
    switch (type) // the cases of the switch in main()
	{
    case -1: case 1: case 2: case 22: case 3: case 33: case 66: case 661:
    case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11:
    case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19:
	break;
    default:
	return "unknown pulse type";
	}
    if (!(power >= 0.0)) // also NaN
	return "power is negative";
    if (power > AmpTableTop()) // POWMAX with the built-in table, the last point of a table file
	return "power is above the top of the power calibration table";
    // Lengths: a negative one wraps in Time2Tics, and the classes below allocate
    // Time2Tics(k*length) tics and then write tic 0, i.e. into a zero-length array
    // when the pulse is too short (review G2-11.5; a zero-length AFP crashed the compiler).
    if (!(length >= 0.0))
	return "length is negative";
    switch (type)
	{
    case 1: case 13: case 14: case 16: // PAdiabatic / PChirpedSquare / PChirpedFlatBlackman (2026-12) /
	// PSquareFreqChange: Time2Tics(length) tics
	if (Time2Tics(length) < 1)
	    return "length is below 4 us: it would round to zero 8 us steps";
	break;
    case 12: // PFlatBlackman: Time2Tics(4*length) tics (2026-12)
	if (Time2Tics(4.0 * length) < 1)
	    return "length is below 1 us: it would round to zero 2 us steps";
	break;
    case 2: case 17: // PBlackman: 1+Time2Tics(4*length) tics, no envelope below 2 us
	if (Time2Tics(4.0 * length) < 1)
	    return "length is below 1 us: the Blackman would have no envelope samples";
	break;
    case 3: // a fixed-lead square block: the two words that stop it need 2 us (2026-12)
	if (BlockSteps(length * 1e6, 1.0) < 2)
	    return "length is below 1.5 us: a square plays at least 2 us";
	break;
    case 9: // a fixed-lead CW block (2026-12)
	if (BlockSteps(length * 1e6, 1.0) < 1)
	    return "length is below 0.5 us: it would round to zero 1 us steps";
	break;
    case 18: case 19: // flat top, edges in us in the HSR column (main passes HSR * 0.001 as wait)
	if (!(wait >= 0.0))
	    return "edge (HSR column, us) is negative";
	if (BlockSteps(length * 1e6, 1.0) < 2)
	    return "length is below 1.5 us: a flat top plays at least 2 us";
	if (2 * 2 * BlockSteps(wait * 1000.0, 2.0) > BlockSteps(length * 1e6, 1.0))
	    return "the two edges (HSR column, us, on the 2 us grid) do not fit in the length";
	break;
    case 6: case 7: case 8: // the HSR column is a wait (ms) for these
	if (!(wait >= 0.0))
	    return "wait (HSR column) is negative";
	break;
    case 10: // PRamseyPhase sizes its pulses from 1/sqrt(power)
	if (!(power > 0.0))
	    return "RamseyPhase needs a power above 0 W";
	break;
	}
    return 0;
    }


int main(int argc, char* argv[])
    {
   // clock_t t1=clock();
   // cout<<"Starting time(ms):"<<t1*1000/CLOCKS_PER_SEC<<endl;
    string filename=""; // name of input file
    // Debug: test calibration fits
/*        cout << "Table of power calibration:" << endl;
        for (unsigned int num = 0; num < 60; num++)
    	{
    	double temp;
    	temp = num*0.05;
    	cout << "Power = " << temp << " W, percent = "<< ((double) Pow2AmpWord(temp))/4096.0 << endl;
    	}
*/
    cout << "NewDDS2-Cooling2.0-Cal-V2, version " << VERSION << endl;
    if (argc<2)
	{
//	    cout << "No input file specified.  Using default: " << DEFAULTFILENAME << endl;
	    filename = DEFAULTFILENAME;
	}
    else if (argc>3)
	{
	    cout << "Too many command line parameters." << endl;
	    cout << "Correct syntax: ";
	    cout << argv[0] << " filename [amplitude table file]" << endl;
	    return -1;
	}
    else // argc must be correct!
	{
	    filename = argv[1];
	    cout << "Using input file " << filename << endl;
	}
    // Remove a RAW file left by an earlier compile, so that a refused or failed compile
    // cannot leave a stale one for the bats / scripts to splice.
    remove(("RAW" + filename).c_str());

    // 2026-11: an optional second argument names an amplitude table file (conversions.cpp, LoadAmpTable).
    // Without it the built-in 2015 table is used and every word is as before. A file that cannot be
    // read as a table refuses the compile: it is never replaced by the built-in table in silence.
    if (argc == 3)
	{
	string why;
	if (LoadAmpTable(argv[2], why) < 0)
	    {
	    cout << "ERROR: amplitude table " << argv[2] << ": " << why << endl;
	    cout << "Refusing " << filename << ": nothing compiled, no RAW file written." << endl;
	    return (REFUSED);
	    }
	}
    cout << AmpTableDescription() << endl;

    unsigned int totalnum ; // count number of pulses
    Pulse pulse; // main pulse (formerly called "test")
    // must create 'pulse' before other Pulses so that the pulses get destroyed in proper order
    // (avoids crash on exit)
    PInit pint;
    PEnd pend;
    PEnd2 pend2;
    PEndC pendC;
    pulse.Append(pint);



    // parse command line and extract filename


#ifdef _DEBUG
    // open debug file
    ofstream fdebug;
    fdebug.open(DEBUGFILE);
    {
    time_t starttime = time(NULL);
    string times(ctime(&starttime));
    fdebug << "BEGIN " << times << endl;
    }
#endif

    { // start a frame to check that the file read code is self-contained
    long double parameters[MAXPULSES][PULSEPARASIZE]; //desired frequency and amplitude from file
    ZeroArray(&parameters[0][0],long(MAXPULSES)*long(PULSEPARASIZE)); // initialize array
//    cout << "Reading " << filename << endl;
    totalnum = 0;
    // Set parameter array
    if (GetPulse(filename.c_str(), MAXPULSES, parameters) == 0) // GetPulse succeeds
	    {

	    // This loop counts and prints out the pulses
	    for (unsigned int num = 0; num < MAXPULSES; num++)
		{//reading once takes ~9.5ms
		// (per-row "Reading pulse N" debug print removed: one line per row up to the end row)
		if (int(parameters[num][4])==0/*int(parameters[num][4]) < 1 || int(parameters[num][4]) > 9)*/ )// Check pulse type in range
		    {
		    totalnum = num;
		    break;
		    }
		}
	    }
	else // GetPulse fails
	    {
	    cout << "Error reading pulse file" << endl;
	    cout << "Aborting." << endl;
	    return -1;
	    }

    cout << "Number of pulses:" << dec << totalnum << endl;

    // Check every row before compiling any (see BadPulseRow).
	{
	unsigned int bad = 0;
	for (unsigned int num = 0; num < totalnum; num++)
	    {
	    const char * why = BadPulseRow(int(parameters[num][4]),
		(double) (parameters[num][2] * 0.001), (double) (parameters[num][1] * 0.001), // as main computes them
		(double) parameters[num][3]);
	    if (why)
		{
		cout << "ERROR: pulse " << dec << num+1 << " (type " << int(parameters[num][4])
		     << ", " << parameters[num][2] << " ms, " << parameters[num][3] << " W): "
		     << why << endl;
		bad++;
		}
	    }
	if (bad)
	    {
	    cout << "Refusing " << filename << ": " << dec << bad
		 << " bad row(s), nothing compiled, no RAW file written." << endl;
	    return (REFUSED);
	    }
	}

    // Create the Pulse train
    // These next variables are redundant, could be removed
    long double f0; //Center frequency, 1uHz resolution
    long double HSR; //Half-frequency sweeping range
    long double duration; //pulse duration
    long double maxpow; // maximum pulse power
    for (unsigned int num = 0; num < totalnum; num++)
        {
	f0       = parameters[num][0];
	HSR      = parameters[num][1];
	duration = parameters[num][2] * 0.001;
	maxpow   = parameters[num][3];
	cout << "Pulse " << dec << num+1 <<": ";
	switch (int(parameters[num][4]))
		{
	case -1: // Power off
	    {
	    cout << "Power off" << endl;
	    POff off;
	    pulse.Append(off);
	    }
	    break;
	case 1: // Adiabatic fast passage
		{
		cout << "Adiabatic, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", Pmax = " << maxpow << "W";
		cout << ", HSR = "<< HSR << "Hz" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PAdiabatic testA(duration, f0, HSR, maxpow);
		pulse.Append(testA);
		pulse.Append(pend2);
		}
		break;

	    case 2: // Blackman pulse
		{
		cout << "Blackman, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", phase = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		// 2026-12: a fixed-lead block (block.h), 2 us steps of the window's average, L on the 2 us grid
		PBlock testB(BlockWords(ENV_BLACKMAN, 2 * BlockSteps(duration * 1e6, 2.0), 0, f0, HSR, maxpow, false)); // HSR = phase in units of pi
		pulse.Append(testB);
		}
		break;

	    case 22: // PStar pulse, three pulse, not the same length, composite pi pulse, 2014-3-13
		{
		cout << "Composite Pi, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", phase = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PStar testBB(duration, f0, HSR, maxpow); // HSR = phase in units of pi
		pulse.Append(testBB);
		pulse.Append(pendC); //phase coherent
		}
		break;

	    case 3: // CW pulse
		{
		cout << "CW pulse, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", phase = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;
#ifdef _DEBUG
		fdebug << "CW pulse, f0 = " << f0;
		fdebug << ", t = " << duration;
		fdebug << ", phase = " << HSR <<"pi";
		fdebug << ", Pmax = " << maxpow << endl;
#endif
		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		// 2026-12: a fixed-lead block (block.h); the RF lasts the typed length (the GUI used to write it 2 us short)
		PBlock testC(BlockWords(ENV_SQUARE, BlockSteps(duration * 1e6, 1.0), 0, f0, HSR, maxpow, false)); // HSR = phase in units of pi
		pulse.Append(testC);
 		//pulse = (pulse + testC) ;
		}
		break;

	    case 33: // CORPSE sequence  2015-5-8
		{
		cout << "BB1 pulse, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", rotation = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PCORPSE testCORPSE(duration, f0, HSR, maxpow); // HSR = phase in units of pi
		pulse.Append(testCORPSE);
		pulse.Append(pendC);

		}
		break;

	    case 66: // bb1 pi-pulse based on square  2015-4-27
		{
		cout << "BB1 pulse, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", rotation = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PBB1 testBB(duration, f0, HSR, maxpow); // HSR = phase in units of pi
		pulse.Append(testBB);
		pulse.Append(pendC);

		}
		break;

	    case 661: // bb1 pi-pulse based on Blackman  2015-4-28
		{
		cout << "BB1 pulse, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", rotation = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PBB12 testBB(duration, f0, HSR, maxpow); // HSR = phase in units of pi
		pulse.Append(testBB);
		pulse.Append(pendC);

		}
		break;

	    case 4: // End pulse
		{
	   		cout << "End Pulse " << endl;
	   		PEnd testD;
	   		pulse.Append(testD);
		}
	   		break;

	    case 5: // pi star CW
		{
	   	   	cout << "1/2 Pi Pulse " << endl;
	   	   	PStarCW testE(duration, f0, maxpow);
	   	   	pulse.Append(testE);
	   	   	pulse.Append(pend);
		}
	   	   	break;

	    case 6: // pi star Blackman
		{
	   	   	cout << "Pi Star Pulse " << endl;
	   	   	PStarBlackman testF(duration,HSR * 0.001, f0, maxpow);
	   	   	pulse.Append(testF);
	   	   	pulse.Append(pend);
		}
	   	   	break;
	    case 7: // Ramsey pulses
		{
		cout << "Ramsey, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", Pmax = " << maxpow << "W";
		cout << ", wait = "<< HSR*0.001 << "s" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PRamsey testG(duration, f0, HSR*0.001, maxpow);
		pulse.Append(testG);
		pulse.Append(pend);
		}
		break;
	    case 8: // Echo pulses
	   	{
	   	cout << "Echo, f0 = " << f0 << "Hz";
	   	cout << ", t = " << duration << "s";
	   	cout << ", Pmax = " << maxpow << "W";
	   	cout << ", wait = "<< HSR*0.001 << "s" << endl;

	   	if (maxpow > POWMAX)
	   	    {
	   	    cout << "WARNING: Power exceeds maximum" << endl;
	   	    }
	   	PEcho testH(duration, f0, HSR*0.001, maxpow);
	   	pulse.Append(testH);
	   	pulse.Append(pend);
	   	}
	   	break;
	    case 9: // Constant pulse (doesn't end)
		{
		cout << "CW pulse, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", phase = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		// 2026-12: a fixed-lead block (block.h) with no end: LEAD + L words, the RF runs on into the next row
		PBlock testI(BlockWords(ENV_SQUARE, BlockSteps(duration * 1e6, 1.0), 0, f0, HSR, maxpow, true)); // HSR = phase in units of pi
		//pulse = (pulse + testC) + pend;
 		pulse.Append(testI);
		}
		break;
	    case 10: // RamseyPhase pulses, with a variable wait time and variable phase
		{
		cout << "RamseyPhase, f0 = " << f0 << "Hz";
		cout << ", wait time t = " << duration << "s";
		cout << ", Pmax = " << maxpow << "W";
		cout << ", phase = "<< HSR << "pi" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PRamseyPhase testJ(duration, f0, HSR, maxpow);
		pulse.Append(testJ);
		pulse.Append(pend);
		}
		break;
	    case 11: // Blackman follower pulse, variable amplitude and phase, same freq as previous one
		{
		cout << "Blackman follower, f0 = previous one";
		cout << ", duration  = " << duration << "s";
		cout << ", Pmax = " << maxpow << "W";
		cout << ", phase = "<< HSR << "pi" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PFollower testK(duration, f0, HSR, maxpow);
		pulse.Append(testK);
		pulse.Append(pendC);
		}
		break;



	    case 12: // Flat Blackman pulse
		{
		cout << "Flat  Blackman, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", phase = " << HSR <<"pi";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		// 2026-12: a fixed-lead block (block.h); L on the 2 us grid, Blackman edges of L/4 each on the 2 us grid
		{
		unsigned long L = 2 * BlockSteps(duration * 1e6, 2.0);
		PBlock testL(BlockWords(ENV_FLAT_BLACKMAN, L, 2 * BlockSteps(L / 4.0, 2.0), f0, HSR, maxpow, false)); // HSR = phase in units of pi
		pulse.Append(testL);
		}
		}
		break;

	    case 18: // flat top with Blackman edges (2026-12): HSR column = the edge length in us
	    case 19: // flat top with Hann (sin^2) edges (2026-12): HSR column = the edge length in us
		{
		unsigned long L = BlockSteps(duration * 1e6, 1.0);
		unsigned long E = 2 * BlockSteps((double) HSR, 2.0);
		cout << (int(parameters[num][4]) == 18 ? "Flat top, Blackman edges" : "Flat top, Hann edges")
		     << ", f0 = " << f0 << "Hz, t = " << L << " us, edges = " << E << " us, Pmax = " << maxpow << "W" << endl;
		PBlock testR(BlockWords(int(parameters[num][4]) == 18 ? ENV_FLAT_BLACKMAN : ENV_FLAT_HANN, L, E, f0, 0.0,
			maxpow, false));
		pulse.Append(testR);
		}
		break;


	    case 13: // Chirped Square
		{
		cout << "Chirped Square, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", HSR = " << HSR <<"Hz";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PChirpedSquare testM(duration, f0, HSR, maxpow); // HSR = phase in units of pi
		pulse.Append(testM);
		pulse.Append(pend2);
		}
		break;


	    case 14: // Flat Blackman pulse with frequency chriping
		{
		cout << "Flat  Blackman with frequency chirp, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", Chirp amplitude  = " << HSR <<"Hz";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PChirpedFlatBlackman testN(duration, f0, HSR, maxpow); // HSR = phase in units of pi
		pulse.Append(testN);
		pulse.Append(pendC);
		}
		break;


	    case 15: // Square pulse with frequency change at the end
		{
		cout << "Square Pulse with frequency change, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", Frequency Change  = " << HSR <<"Hz";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PConstant testC(duration, f0, 0, maxpow); // 0 = phase in units of pi
		PConstant testO(duration*0.05, f0+HSR, 0, 0); // 0 = phase in units of pi
		pulse.Append(testC);
		pulse.Append(testO);
		pulse.Append(pendC);
		}
		break;

	    case 16: // Square pulse with frequency change at the beginning and end all in one pulse
		{
		cout << "Square Pulse with frequency change, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", Frequency Change  = " << HSR <<"Hz";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PSquareFreqChange testP(duration, f0, HSR, maxpow); // HSR = phase in units of pi
		pulse.Append(testP);
		pulse.Append(pendC);
		}
		break;

	    case 17: // Blackman pulse with zero amplitude before and after with half the length for those
		{
		cout << "Blackman with empty spaces around, f0 = " << f0 << "Hz";
		cout << ", t = " << duration << "s";
		cout << ", Frequency Change  = " << HSR <<"Hz";
		cout << ", Pmax = " << maxpow << "W" << endl;

		if (maxpow > POWMAX)
		    {
		    cout << "WARNING: Power exceeds maximum" << endl;
		    }
		PConstant testC(duration*0.5, f0, HSR, 0); // 0 = phase in units of pi
		PBlackman testQ(duration, f0, HSR, maxpow); // 0 = phase in units of pi
		pulse.Append(testC);
		pulse.Append(testQ);
		pulse.Append(testC);
		pulse.Append(pendC);
		}
		break;


	    default: // not reached: BadPulseRow refuses unknown types before this loop
		{
		// was "num = 101", which in a list longer than 102 rows skipped to row 102
		// and carried on (review G2-11.3)
		cout << "ERROR: undefined pulse type " << int(parameters[num][4]) << " in pulse "
		     << num+1 << ". Refusing " << filename << ", no RAW file written." << endl;
		return (REFUSED);
		}
		}
	}
    cout << "Number of pulses: " << dec << totalnum << endl;

    }
//    clock_t t3=clock();
//        cout<<"After reading(ms):"<<t3*1000/CLOCKS_PER_SEC<<endl;

    DDSIOWord *compressed = pulse.Compressed(); // Compress the pulse to remove redundant IO writes
#ifdef _DEBUG
    cout << "Pulse definitions complete." << endl;
    //cout << "Ready to test output.  Press ENTER to continue." << endl;
    //getchar();
#endif
    int ioerror=0;

    uInt32 * outputarray;
    outputarray = new uInt32[pulse.ios];

    // Build outputarray of raw IO data (move this into IO?)
    for (unsigned int ii = 0; ii < pulse.ios; ii++)
	{
	outputarray[ii] = compressed[ii].RawIO;
	}

    cout<<"Number of data words: "<<dec<<pulse.ios<<endl;
    cout<<"FIFO clock rate: "<<dec<<FIFOCLOCK<< " Hz"<<endl;
 //   cout<<"Before update(ms):"<<clock()*1000/CLOCKS_PER_SEC<<endl;
   // ioerror = IO(outputarray, pulse.ios);
 //   cout << "IO error status (0 = ok): " << dec << ioerror << endl;


    // for Debug only: make DATA.TXT file
	{
	cout << "Begin file output" << endl;
	ofstream pFile;
	string str="RAW";
	str.append(filename);
	pFile.open(str.c_str());

	//pFile << pulse.ios << endl;
	for (unsigned int i = 16; i < pulse.ios; i++)
	    {
	    pFile << hex << outputarray[i] << '\n';   // jump the reset session
	    //dec << i << endl;
	    }
	pFile.close();
	cout << "End file output" << endl;
	}







    // clear dynamic variables
    delete[] outputarray; outputarray = NULL;



    return (0);
    } // end main

