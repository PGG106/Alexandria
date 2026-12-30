#pragma once

#include <cstdint>
#include <array>
#include <vector>
#include <cassert>
#include <cmath>

#include "bitboard.h"
#include "simd.h"
#include "types.h"

struct Position;
struct BoardState;
// Net arch: (768xINPUT_BUCKETS + THREAT_INPUTS -> L1_SIZE)x2 ->16-> 32 -> 1xOUTPUT_BUCKETS
constexpr bool MERGE_KING_PLANES = false;
constexpr bool DUAL_ACTIVATION = true;
constexpr int NUM_INPUTS = 768;
constexpr int INPUT_BUCKETS = 32;
constexpr int PAWN_PAIR_INPUTS = 96 * 95 / 2;
// Threat inputs: (attacker, attacker square, attacked square, attacked piece) tuples, split in two halves
// depending on whether the attacker belongs to the perspective's owner or to the opponent.
constexpr int THREAT_INPUTS_PER_SIDE = 29904;
constexpr int THREAT_INPUTS = PAWN_PAIR_INPUTS + 2 * THREAT_INPUTS_PER_SIDE;
constexpr int MAX_PAWN_PAIR_FEATURES = 128;
// Upper bound on the active threat features per perspective (asspulled)
constexpr int MAX_THREAT_FEATURES = 128;
constexpr int L1_SIZE = 1024;
constexpr int L2_SIZE = 16;
constexpr int EFFECTIVE_L2_SIZE = 16 * (1 + DUAL_ACTIVATION);
constexpr int L3_SIZE = 32;
constexpr int OUTPUT_BUCKETS = 8;

constexpr int FT_QUANT  = 255;
constexpr int L1_QUANT  = 64;
constexpr int FT_SHIFT  = 10;
constexpr int NET_SCALE = 362;

constexpr float L1_MUL  = float(1 << FT_SHIFT) / float(FT_QUANT * FT_QUANT * L1_QUANT);

#if defined(USE_SIMD)
constexpr int FT_CHUNK_SIZE = sizeof(vepi16) / sizeof(int16_t);
constexpr int L1_CHUNK_SIZE = sizeof(vepi8 ) / sizeof(int8_t);
constexpr int L2_CHUNK_SIZE = sizeof(vps32 ) / sizeof(float);
constexpr int L3_CHUNK_SIZE = sizeof(vps32 ) / sizeof(float);
constexpr int L1_CHUNK_PER_32 = sizeof(int32_t) / sizeof(int8_t);
#else
constexpr int L1_CHUNK_PER_32 = 1;
#endif

constexpr int buckets[64] = {
     0,  1,  2,  3,  3,  2,  1,  0,
     4,  5,  6,  7,  7,  6,  5,  4,
     8,  9, 10, 11, 11, 10,  9,  8,
    12, 13, 14, 15, 15, 14, 13, 12,
    16, 17, 18, 19, 19, 18, 17, 16,
    20, 21, 22, 23, 23, 22, 21, 20,
    24, 25, 26, 27, 27, 26, 25, 24,
    28, 29, 30, 31, 31, 30, 29, 28};

[[nodiscard]] inline int getBucket(int kingSquare, int side) {
   const auto finalKingSq = side == WHITE ? (kingSquare ^ 56) : (kingSquare);
   return buckets[finalKingSq];
}

using NNUEIndices = std::array<std::size_t, 2>;

struct QuantisedNetwork {
    int16_t FTWeights[INPUT_BUCKETS * NUM_INPUTS * L1_SIZE];
    int8_t  ThreatWeights[THREAT_INPUTS * L1_SIZE];
    int16_t FTBiases [L1_SIZE];
    int8_t  L1Weights[L1_SIZE][OUTPUT_BUCKETS][L2_SIZE];
    float   L1Biases [OUTPUT_BUCKETS][L2_SIZE];
    float   L2Weights[EFFECTIVE_L2_SIZE][OUTPUT_BUCKETS][L3_SIZE];
    float   L2Biases [OUTPUT_BUCKETS][L3_SIZE];
    float   L3Weights[L3_SIZE][OUTPUT_BUCKETS];
    float   L3Biases [OUTPUT_BUCKETS];
};

struct Network {
    int16_t FTWeights[INPUT_BUCKETS * NUM_INPUTS * L1_SIZE];
    int8_t  ThreatWeights[THREAT_INPUTS * L1_SIZE];
    int16_t FTBiases [L1_SIZE];
    int8_t  L1Weights[OUTPUT_BUCKETS][L1_SIZE * L2_SIZE];
    float   L1Biases [OUTPUT_BUCKETS][L2_SIZE];
    float   L2Weights[OUTPUT_BUCKETS][EFFECTIVE_L2_SIZE * L3_SIZE];
    float   L2Biases [OUTPUT_BUCKETS][L3_SIZE];
    float   L3Weights[OUTPUT_BUCKETS][L3_SIZE];
    float   L3Biases [OUTPUT_BUCKETS];
};

extern const Network* net;

struct NNUE {

    using PovAccumulator = std::array<int16_t, L1_SIZE>;

    struct PsqtDelta {
        uint8_t piece;
        Square square;
    };

    struct alignas(64) PsqtAccumulator {
        std::array<PovAccumulator, 2> values;
        PsqtDelta added[2], removed[2];
        int addedCount = 0, removedCount = 0;
        bool computed[2] = {};
        bool needsRefresh[2] = {};

        void reset(bool refresh) {
            addedCount = removedCount = 0;
            computed[WHITE] = computed[BLACK] = false;
            needsRefresh[WHITE] = needsRefresh[BLACK] = refresh;
        }
    };

    struct ThreatDelta {
        uint8_t attacker;
        uint8_t from;
        uint8_t victim;
        uint8_t to;
    };

    struct alignas(64) ThreatAccumulator {
        std::array<PovAccumulator, 2> values;

        ThreatDelta added[128];
        ThreatDelta removed[128];

        int addedCount = 0;
        int removedCount = 0;

        bool computed[2] = {};
        bool needsRefresh[2] = {};

        void reset(bool refresh) {
            addedCount = removedCount = 0;
            computed[WHITE] = computed[BLACK] = false;
            needsRefresh[WHITE] = needsRefresh[BLACK] = refresh;
        }
    };

    struct alignas(64) FinnyTableEntry {
        NNUE::PovAccumulator accumCache;
        Bitboard occupancies[12] = {};

        FinnyTableEntry() {
            for (int i = 0; i < L1_SIZE; ++i)
                accumCache[i] = net->FTBiases[i];
        }
    };

    using FinnyTable = std::array<std::array<std::array<FinnyTableEntry, 2>, INPUT_BUCKETS>, 2>;

    static void refreshPsqt(const Bitboard *bitboards, FinnyTableEntry &cachedEntry, int side, int kingBucket, bool flip);
    static const PovAccumulator &updatePsqtAccumulator(Position *pos, FinnyTable *FinnyPointer, int side);

    static void activateAffine(Position *pos, FinnyTable *FinnyPointer, const ThreatAccumulator &threatAccumulator,
                               uint16_t *base, uint16_t *nnzIndices, int &nnzCount, uint8_t *output);
    static void povActivateAffine(Position *pos, FinnyTable *FinnyPointer, int side, const PovAccumulator &threatValues,
                                  uint16_t *base, uint16_t *nnzIndices, int &nnzCount, uint8_t *output);

    static void propagateL1(const uint8_t *inputs, uint16_t *nnzIndices, int nnzCount, const int8_t *weights, const float *biases, float *output);
    static void propagateL2(const float *inputs, const float *weights, const float *biases, float *output);
    static void propagateL3(const float *inputs, const float *weights, const float bias, float &output);

    static int output(Position *pos, FinnyTable* FinnyPointer);
    static void init();
    static size_t getPsqtIndex(const int piece, const int square, const int side, const int bucket, const bool flip);
    static int getThreatIndex(int attacker, int victim, Square from, Square to, int perspective, bool flip);
    static int getThreatFeatures(const BoardState &state, int side, bool flip, uint16_t *indices);

    static void recordPieceAddedThreats(const Position *pos, int piece, int square, ThreatAccumulator &accumulator);
    static void recordPieceRemovedThreats(const Position *pos, int piece, int square, ThreatAccumulator &accumulator);
    static void updateThreatAccumulators(Position *pos);
};

// NNZTable stores all the possible 8-bit combinations, active indices and active indices count
struct NNZEntry {
    uint16_t indices[8];
    int      count;
};

struct NNZTable {
    NNZEntry table[256];

    NNZTable() {
        for (uint16_t i = 0; i <= 255; ++i) {
            this->table[i].count = CountBits(i);
            Bitboard j = i;
            uint16_t k = 0;
            while (j)
                this->table[i].indices[k++] = popLsb(j);
        }
    };
};

extern NNZTable nnzTable;