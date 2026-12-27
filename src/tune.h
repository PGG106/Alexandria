#pragma once
#include <string>
#include <vector>
#include <iostream>
#include <unordered_map>

/*
How tuning works in alex, a brief summary:
To add a variable for tuning we call the addTune function in initTunables, this will do 2 things
1) create a "tunable param" object with all the info we have to feed to the OB spsa input, this info can be dumped using the uci command "tune"
2) add the parameter to an unordered map.
3) do some cursed getter macro wizardry with the TUNE_PARAM macro
*/

// Very cursed macro wizardry to set and fetch the values without having to manually swap in hashtable accesses, it's good because Ciekce did this
// Start with the case where we are actually tuning
#ifdef TUNE
#define STRINGIFY(x) #x
#define HELPER1(x) STRINGIFY(GCC diagnostic ignored x)
#define GCC_WARNING(x) _Pragma(HELPER1(x))
#define TUNE_PARAM(Name, Default, Min, Max, C_end, R_end) \
        _Pragma("GCC diagnostic push") \
        GCC_WARNING("-Wdangling-reference")               \
        inline const int& tuned_##Name = addTune(#Name, Default, Default, Min, Max, C_end, R_end); \
        _Pragma("GCC diagnostic pop") \
        inline int Name() { return tuned_##Name; }
#else
#define TUNE_PARAM(Name, Default, Min, Max, C_end, R_end) \
        constexpr int Name() { return Default; }
#endif

#ifdef TUNE_TM
#define STRINGIFY(x) #x
#define HELPER1(x) STRINGIFY(GCC diagnostic ignored x)
#define GCC_WARNING(x) _Pragma(HELPER1(x))
#define TUNE_TM_PARAM(Name, Default, Min, Max, C_end, R_end) \
        _Pragma("GCC diagnostic push") \
        GCC_WARNING("-Wdangling-reference")               \
        inline const int& tuned_##Name = addTune(#Name, Default, Default, Min, Max, C_end, R_end); \
        _Pragma("GCC diagnostic pop") \
        inline int Name() { return tuned_##Name; }
#else
#define TUNE_TM_PARAM(Name, Default, Min, Max, C_end, R_end) \
        constexpr int Name() { return Default; }
#endif



// This class acts as a fancy string constructor, it's used just to store all the info OB wants for a tune
struct tunable_param {
    std::string name;
    int defaultValue;
    int currValue;
    int minValue;
    int maxValue;
    float C_end;
    float R_end;

    friend std::ostream& operator<<(std::ostream& os, const tunable_param& param)
    {
        os << param.name << ", ";
        os << "int, ";
        os << param.currValue << ", ";
        os << param.minValue << ", ";
        os << param.maxValue << ", ";
        os << param.C_end << ", ";
        os << param.R_end;
        return os;
    }
};
inline std::unordered_map<std::string, tunable_param> &tunableParams()
{
    static std::unordered_map<std::string, tunable_param> tunableParams{};
    return tunableParams;
}

inline std::vector<tunable_param> &tunables()
{
    static std::vector<tunable_param> tunables{};
    return tunables;
}

// Actual functions to init and update variables
inline const int &addTune(std::string name, int defaultValue, int curr_value, int min_value, int max_value, float C_end, float R_end)
{
    tunable_param &param = tunableParams()[name];
    param = tunable_param{name, defaultValue, curr_value, min_value, max_value, C_end, R_end};
    tunables().push_back(param);
    return param.currValue;
}

// Handles the update of a variable being tuned
inline bool updateTuneVariable(std::string tune_variable_name, int value)
{
    auto iter = tunableParams().find(tune_variable_name);

    if (iter == tunableParams().end())
    {
        return false;
    }

    iter->second.currValue = value;
    return true;
}

// TM STUFF
// SOFT/HARD bounds
TUNE_TM_PARAM(optScaleFixed, 25, 10, 55, 2, 0.002)
TUNE_TM_PARAM(optScaleTimeLeft, 200, 75, 350, 15, 0.002)

// Bestmove stability
TUNE_TM_PARAM(bmScale1, 238, 50, 300, 10, 0.002)
TUNE_TM_PARAM(bmScale2, 129, 50, 200, 10, 0.002)
TUNE_TM_PARAM(bmScale3, 107, 50, 150, 6, 0.002)
TUNE_TM_PARAM(bmScale4, 91, 40, 110, 5, 0.002)
TUNE_TM_PARAM(bmScale5, 71, 35, 100, 5, 0.002)

// Eval stability
TUNE_TM_PARAM(evalScale1, 125, 90, 160, 4, 0.002)
TUNE_TM_PARAM(evalScale2, 115, 80, 150, 4, 0.002)
TUNE_TM_PARAM(evalScale3, 103, 80, 150, 4, 0.002)
TUNE_TM_PARAM(evalScale4, 92, 60, 130, 4, 0.002)
TUNE_TM_PARAM(evalScale5, 87, 40, 110, 4, 0.002)

// Node Tm
TUNE_TM_PARAM(nodeTmBase, 153, 100, 300, 10, 0.002)
TUNE_TM_PARAM(nodeTmMultiplier, 174, 80, 250, 8, 0.002)

// Score-loss TM scaling
TUNE_TM_PARAM(scoreTmBase, 86, 0, 150, 8, 0.002)
TUNE_TM_PARAM(scoreTmIDPrev, 10, 0, 20, 2, 0.002)
TUNE_TM_PARAM(scoreTmPrevSearch, 25, 0, 50, 3, 0.002)
TUNE_TM_PARAM(scoreTmClampMin, 81, 0, 150, 6, 0.002)
TUNE_TM_PARAM(scoreTmClampMax, 150, 75, 225, 8, 0.002)

// Search
TUNE_PARAM(aspWinDelta, 9, 2, 15, 1, 0.002)
TUNE_PARAM(aspWinPrevevalDiv, 19638, 12000, 25000, 512, 0.002)
TUNE_PARAM(evalHistSlope, -11, -30, 10, 2, 0.002)
TUNE_PARAM(evalHistMin, -1881, -3000, 0, 64, 0.002)
TUNE_PARAM(evalHistMax, 1448, 0, 3000, 64, 0.002)
TUNE_PARAM(evalHistOffset, 616, -1000, 2000, 32, 0.002)
TUNE_PARAM(rfpDepthMargin, 67, 40, 200, 10, 0.002)
TUNE_PARAM(rfpImprovingMargin, 52, 0, 200, 10, 0.002)
TUNE_PARAM(rfpIIRMargin, 65, 0, 200, 10, 0.002)
TUNE_PARAM(rfpMinMargin, -92, -300, 200, 8, 0.002)
TUNE_PARAM(nmpReductionEvalDivisor, 194, 100, 400, 20, 0.002)
TUNE_PARAM(nmpDepthMargin, 25, 5, 60, 3, 0.002)
TUNE_PARAM(nmpOffset, 201, -300, 400, 20, 0.002)
TUNE_PARAM(razoringCoeff, 327, 100, 600, 25, 0.002)
TUNE_PARAM(probcutBaseMargin, 269, 100, 500, 20, 0.002)
TUNE_PARAM(probcutImprovingOffset, 59, -150, 150, 10, 0.002)
TUNE_PARAM(historyQuietLmrDivisor, 10216, 4096, 16383, 800, 0.002)
TUNE_PARAM(historyNoisyLmrDivisor, 5994, 2048, 16383, 600, 0.002)
TUNE_PARAM(doDeeperBaseMargin, 82, 1, 200, 12, 0.002)
TUNE_PARAM(doShallowerBaseMargin, 25, -100, 100, 8, 0.002)
TUNE_PARAM(hindsightEval, 142, 50, 300, 10, 0.002)
TUNE_PARAM(singularDoubleExtensionMargin, 13, 0, 100, 4, 0.002)
TUNE_PARAM(singularTripleExtensionMargin, 65, 0, 200, 8, 0.002)
TUNE_PARAM(qsBaseFutility, 327, -500, 500, 25, 0.002)
TUNE_PARAM(qsSEEmargin, -42, -150, 1, 10, 0.002)
// HH
TUNE_PARAM(historyBonusMul, 387, 1, 1500, 32, 0.002)
TUNE_PARAM(historyBonusOffset, 272, -1024, 1024, 64, 0.002)
TUNE_PARAM(historyBonusMax, 3457, 1, 4096, 256, 0.002)
TUNE_PARAM(historyMalusMul, 370, 1, 1500, 32, 0.002)
TUNE_PARAM(historyMalusOffset, 79, -1024, 1024, 64, 0.002)
TUNE_PARAM(historyMalusMax, 962, 1, 4096, 128, 0.002)
// Capthist
TUNE_PARAM(capthistoryBonusMul, 350, 1, 1500, 32, 0.002)
TUNE_PARAM(capthistoryBonusOffset, -212, -1024, 1024, 64, 0.002)
TUNE_PARAM(capthistoryBonusMax, 2786, 1, 4096, 256, 0.002)
TUNE_PARAM(capthistoryMalusMul, 374, 1, 1500, 32, 0.002)
TUNE_PARAM(capthistoryMalusOffset, -112, -1024, 1024, 64, 0.002)
TUNE_PARAM(capthistoryMalusMax, 1259, 1, 4096, 256, 0.002)
// Conthist
TUNE_PARAM(conthistoryBonusMul, 164, 1, 1500, 32, 0.002)
TUNE_PARAM(conthistoryBonusOffset, -119, -1024, 1024, 64, 0.002)
TUNE_PARAM(conthistoryBonusMax, 2157, 1, 4096, 256, 0.002)
TUNE_PARAM(conthistoryMalusMul, 386, 1, 1500, 32, 0.002)
TUNE_PARAM(conthistoryMalusOffset, 58, -1024, 1024, 64, 0.002)
TUNE_PARAM(conthistoryMalusMax, 988, 1, 4096, 128, 0.002)
TUNE_PARAM(conthistoryTTMalusMul, 170, 1, 1500, 32, 0.002)
TUNE_PARAM(conthistoryTTMalusMax, 459, 1, 2048, 64, 0.002)
// Pawnhist
TUNE_PARAM(pawnhistoryBonusMul, 221, 1, 1500, 32, 0.002)
TUNE_PARAM(pawnhistoryBonusOffset, -32, -1024, 1024, 64, 0.002)
TUNE_PARAM(pawnhistoryBonusMax, 2572, 1, 4096, 256, 0.002)
TUNE_PARAM(pawnhistoryMalusMul, 454, 1, 1500, 32, 0.002)
TUNE_PARAM(pawnhistoryMalusOffset, -72, -1024, 1024, 64, 0.002)
TUNE_PARAM(pawnhistoryMalusMax, 785, 1, 4096, 256, 0.002)
// Corrhist
TUNE_PARAM(corrhistoryPawnWeight, 21, 1, 256, 4, 0.002)
TUNE_PARAM(corrhistoryNonPawnWeight, 28, 1, 256, 4, 0.002)
TUNE_PARAM(contCorrthistoryWeight, 29, 1, 256, 4, 0.002)
TUNE_PARAM(contCorrthistoryWeight2, 25, 1, 256, 4, 0.002)

// Roothist
TUNE_PARAM(roothistoryBonusMul, 213, 1, 1500, 32, 0.002)
TUNE_PARAM(roothistoryBonusOffset, 243, -1024, 1024, 64, 0.002)
TUNE_PARAM(roothistoryBonusMax, 1517, 1, 4096, 256, 0.002)
TUNE_PARAM(roothistoryMalusMul, 385, 1, 1500, 32, 0.002)
TUNE_PARAM(roothistoryMalusOffset, 65, -1024, 1024, 64, 0.002)
TUNE_PARAM(roothistoryMalusMax, 946, 1, 4096, 256, 0.002)
// LMR
TUNE_PARAM(lmrQuietBase, 111, 40, 150, 7, 0.002)
TUNE_PARAM(lmrQuietDivisor, 223, 150, 500, 15, 0.002)
TUNE_PARAM(lmrNoisyBase, -36, -70, 100, 7, 0.002)
TUNE_PARAM(lmrNoisytDivisor, 265, 150, 500, 15, 0.002)
// In 1024ths of a ply
TUNE_PARAM(lmrQuietOffset, -160, -2048, 2048, 150, 0.002)
TUNE_PARAM(lmrNoisyOffset, 75, -2048, 2048, 150, 0.002)
TUNE_PARAM(lmrCutNode, 2334, 0, 4096, 300, 0.002)
TUNE_PARAM(lmrNotImproving, 931, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrCheck, 917, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrRefutation, 1023, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrTtPv, 989, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrTtPvCutNode, 773, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrComplexity, 896, 0, 2048, 150, 0.002)
// Forward pruning
TUNE_PARAM(lmrDepthDivisor, 7006, 2048, 16383, 600, 0.002)
TUNE_PARAM(seeQuietMargin, -97, -150, -20, 5, 0.002)
TUNE_PARAM(seeNoisyMargin, -25, -100, -1, 3, 0.002)
TUNE_PARAM(futilityCoeff0, 178, 0, 450, 20, 0.002)
TUNE_PARAM(futilityCoeff1, 131, 40, 200, 10, 0.002)
TUNE_PARAM(histPruningMargin, -4081, -16384, 0, 256, 0.002)
// LMP
TUNE_PARAM(lmpBase, 197, 0, 500, 30, 0.002)
TUNE_PARAM(lmpMul, 50, 20, 150, 6, 0.002)
TUNE_PARAM(lmpImprovingBase, 314, 0, 800, 50, 0.002)
TUNE_PARAM(lmpImprovingMul, 101, 40, 250, 10, 0.002)
// Reduction table used by forward pruning, kept separate from the LMR one
TUNE_PARAM(pruningQuietBase, 121, 0, 250, 10, 0.002)
TUNE_PARAM(pruningQuietDivisor, 197, 150, 500, 15, 0.002)
TUNE_PARAM(pruningNoisyBase, -34, -150, 100, 10, 0.002)
TUNE_PARAM(pruningNoisyDivisor, 240, 150, 500, 15, 0.002)

// Speculative wall of suffering
TUNE_PARAM(lmrNoisyCutNode, 2035, 0, 4096, 300, 0.002)
TUNE_PARAM(lmrNoisyNotImproving, 983, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrNoisyCheck, 1103, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrEvalAlpha, 749, -1024, 2048, 300, 0.002) // per 128 eval units
TUNE_PARAM(lmrCutoffCount, 224, -1024, 2048, 150, 0.002)
TUNE_PARAM(lmrTtMoveExtended, -48, -1024, 2048, 200, 0.002)
TUNE_PARAM(lmrTtCapture, 38, -1024, 2048, 150, 0.002)
TUNE_PARAM(lmrNoTtMove, -128, -1024, 2048, 200, 0.002)
TUNE_PARAM(lmrTtDepth, -41, -1024, 2048, 150, 0.002)
TUNE_PARAM(lmrTtPvFailLow, 213, -1024, 2048, 150, 0.002)
TUNE_PARAM(lmrAlphaRaised, 36, -1024, 2048, 200, 0.002)
TUNE_PARAM(lmrInCheck, 253, -1024, 2048, 150, 0.002)
TUNE_PARAM(lmrCorrection, 296, -1024, 2048, 300, 0.002) // per 128 eval units
TUNE_PARAM(lmrMoveCount, 27, -64, 256, 12, 0.002)
TUNE_PARAM(lmrCapturedValue, 160, -4096, 4096, 500, 0.002) // per 1024 eval units
TUNE_PARAM(lmrAllNode, -108, -256, 768, 64, 0.002)

// wall of "this could be poisoned"
TUNE_PARAM(aspWinDeltaMul, 134, 110, 220, 8, 0.002)
TUNE_PARAM(lmrComplexityThreshold, 65, 0, 200, 10, 0.002)
TUNE_PARAM(hindsightExtEval, 1, -200, 200, 20, 0.002)
TUNE_PARAM(rfpReturnWeight, 473, 0, 1024, 100, 0.002)
TUNE_PARAM(nmpDepthDivisor, 254, 150, 600, 30, 0.002)
TUNE_PARAM(razoringBase, 0, -200, 300, 30, 0.002)
TUNE_PARAM(singularBetaMargin, 643, 128, 1536, 80, 0.002)
TUNE_PARAM(singularBetaTtPvMargin, 1149, 0, 2048, 128, 0.002)
TUNE_PARAM(multicutWeight, 1036, 0, 1280, 100, 0.002)
TUNE_PARAM(doDeeperDepthMul, 171, 0, 600, 40, 0.002)
TUNE_PARAM(doShallowerDepthMul, 141, 0, 400, 25, 0.002)
TUNE_PARAM(lmrResearchBonusScale, 1225, 0, 2048, 150, 0.002)
TUNE_PARAM(lmrResearchMalusScale, 939, 0, 2048, 150, 0.002)
TUNE_PARAM(qsStandPatWeight, 450, 0, 1024, 100, 0.002)
TUNE_PARAM(qsReturnWeight, 404, 0, 1024, 100, 0.002)

// Move ordering
TUNE_PARAM(mpMvvWeight, 1133, 256, 2048, 128, 0.002)
TUNE_PARAM(mpSeeScoreDivisor, 3156, 1200, 9600, 400, 0.002)
TUNE_PARAM(mpSeeOffset, 197, -100, 500, 30, 0.002)
TUNE_PARAM(mpHHWeight, 1224, 0, 2048, 128, 0.002)
TUNE_PARAM(mpCont1Weight, 896, 0, 2048, 128, 0.002)
TUNE_PARAM(mpCont2Weight, 1024, 0, 2048, 128, 0.002)
TUNE_PARAM(mpCont4Weight, 792, 0, 2048, 128, 0.002)
TUNE_PARAM(mpCont6Weight, 766, 0, 2048, 128, 0.002)
TUNE_PARAM(mpPawnWeight, 953, 0, 2048, 128, 0.002)
// search history
TUNE_PARAM(searchHHWeight, 866, 0, 2048, 128, 0.002)
TUNE_PARAM(searchCont1Weight, 841, 0, 2048, 128, 0.002)
TUNE_PARAM(searchCont2Weight, 755, 0, 2048, 128, 0.002)
TUNE_PARAM(searchCont4Weight, 654, 0, 2048, 128, 0.002)
TUNE_PARAM(searchPawnWeight, 1036, 0, 2048, 128, 0.002)
TUNE_PARAM(contUpdate1Weight, 1127, 0, 2048, 128, 0.002)
TUNE_PARAM(contUpdate2Weight, 1251, 0, 2048, 128, 0.002)
TUNE_PARAM(contUpdate4Weight, 877, 0, 2048, 128, 0.002)
TUNE_PARAM(contUpdate6Weight, 981, 0, 2048, 128, 0.002)
// Correction hitsory update
TUNE_PARAM(corrhistBonusDivisor, 824, 200, 2400, 100, 0.002)
TUNE_PARAM(corrhistBonusClamp, 264, 64, 512, 32, 0.002)

// eval scaling
TUNE_PARAM(evalMaterialBase, 24122, 8000, 40000, 1200, 0.002)
TUNE_PARAM(evalPawnValue, 87, 0, 250, 15, 0.002)
TUNE_PARAM(evalKnightValue, 419, 200, 700, 35, 0.002)
TUNE_PARAM(evalBishopValue, 415, 200, 700, 35, 0.002)
TUNE_PARAM(evalRookValue, 712, 350, 1000, 50, 0.002)
TUNE_PARAM(evalQueenValue, 1004, 600, 1600, 80, 0.002)
TUNE_PARAM(evalFiftyMoveScale, 192, 130, 400, 15, 0.002)

