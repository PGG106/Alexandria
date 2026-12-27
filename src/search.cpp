#include <algorithm>
#include <cassert>
#include <iostream>
#include "bitboard.h"
#include "move.h"
#include "search.h"
#include "history.h"
#include "attack.h"
#include "eval.h"
#include "makemove.h"
#include "misc.h"
#include "threads.h"
#include "movepicker.h"
#include "ttable.h"
#include "movegen.h"
#include "time_manager.h"
#include "io.h"
#include "types.h"

// Returns true if the position is a 2-fold repetition, false otherwise
static bool IsRepetition(const Position* pos, const std::vector<ZobristKey>& keyHistory) {
    assert(pos->state().hisPly >= pos->get50MrCounter());
    int counter = 0;
    // How many moves back should we look at most, aka our distance to the last irreversible move
    int distance = std::min(pos->get50MrCounter(), pos->getPlyFromNull());
    // Get the point our search should start from
    auto startingPoint = keyHistory.size();
    // Scan backwards from the first position where a repetition is possible (4 half moves ago) for at most distance steps
    for (int index = 4; index <= distance; index += 2)
        // if we found the same position hashkey as the current position
        if (keyHistory[startingPoint - index] == pos->getPoskey()) {

            // we found a 2-fold repetition within the search tree
            if (index < pos->history.head)
                return true;

            counter++;
            // we found a 3-fold repetition which occurred in part before or at root
            if (counter >= 2)
                return true;
        }
    return false;
}

// Returns true if the position is a draw via the 50mr rule
static bool Is50MrDraw(Position* pos) {

    if (pos->get50MrCounter() >= 100) {

        // If there's no risk we are being checkmated return true
        if (!pos->getCheckers())
            return true;

        // if we are in check make sure it's not checkmate
        MoveList moveList;
        // generate moves
        GenerateMoves(&moveList, pos, MOVEGEN_ALL);
        for (int i = 0; i < moveList.count; i++) {
            const Move move = moveList.moves[i].move;
            if (IsLegal(pos, move)) {
                return true; // We have at least one legal move, so it is a draw
            }
        }
        return false; // We have no legal moves, it is checkmate
    }

    return false;
}

// If we triggered any of the rules that forces a draw or we know the position is a draw return a draw score
bool IsDraw(Position* pos, const std::vector<ZobristKey>& keyHistory) {
    // if it's a 3-fold repetition, the fifty moves rule kicked in or there isn't enough material on the board to give checkmate then it's a draw
    return IsRepetition(pos, keyHistory)
        || Is50MrDraw(pos);
}

bool isMate(const int score) {
    return (score > MATE_FOUND);
}

bool isMated(const int score) {
    return (score < -MATE_FOUND);
}

bool isDecisive(const int score) {
    return isMate(score) || isMated(score);
}

// ClearForSearch handles the cleaning of the post and the info parameters to start search from a clean state
void ClearForSearch(ThreadData* td) {
    // Extract data structures from ThreadData
    SearchInfo* info = &td->info;

    // Reset plies and search info
    info->starttime = GetTimeMs();
    info->nodes = 0;
    info->seldepth = 0;

    // Main thread clears pvTable, nodeSpentTable, and unpauses any eventual search thread
    if (td->id == 0) {
        // Clean the Pv array
        std::memset(&pvTable, 0, sizeof(pvTable));
        // Clean the node table
        std::memset(nodeSpentTable, 0, sizeof(nodeSpentTable));

        for (auto& helper_thread : threads_data)
            helper_thread.info.stopped = false;
    }
}

// returns a bitboard of all the attacks to a specific square
static inline Bitboard AttacksTo(const Position* pos, const unsigned int to, Bitboard occ) {
    Bitboard attackingBishops = getPieceBB(pos, BISHOP) | getPieceBB(pos, QUEEN);
    Bitboard attackingRooks = getPieceBB(pos, ROOK) | getPieceBB(pos, QUEEN);

    return (getPawnAttacks(to, WHITE) & pos->getPieceColorBB(PAWN, BLACK))
         | (getPawnAttacks(to, BLACK) & pos->getPieceColorBB(PAWN, WHITE))
         | (getKnightAttacks(to) & getPieceBB(pos, KNIGHT))
         | (getKingAttacks(to) & getPieceBB(pos, KING))
         | (getBishopAttacks(to, occ) & attackingBishops)
         | (getRookAttacks(to, occ) & attackingRooks);
}

// inspired by the Weiss engine
bool SEE(const Position* pos, const Move move, const int threshold) {

    // We can't win any material from castling, nor can we lose any
    if (isCastle(move))
        return threshold <= 0;

    auto to = To(move);
    auto from = From(move);

    auto target = isEnpassant(move) ? PAWN : pos->PieceOn(to);
    auto promo = getPromotedPiecetype(move);
    int value = SEEValue[target] - threshold;

    // If we promote, we get the promoted piece and lose the pawn
    if (isPromo(move))
        value += SEEValue[promo] - SEEValue[PAWN];

    // If we can't beat the threshold despite capturing the piece,
    // it is impossible to beat the threshold
    if (value < 0)
        return false;

    int attacker = pos->PieceOn(from);

    // If we get captured, we lose the moved piece,
    // or the promoted piece in the case of promotions
    value -= isPromo(move) ? SEEValue[promo] : SEEValue[attacker];

    // If we still beat the threshold after losing the piece,
    // we are guaranteed to beat the threshold
    if (value >= 0)
        return true;

    // It doesn't matter if the to square is occupied or not
    Bitboard occupied = pos->Occupancy(BOTH) ^ (1ULL << from);
    // In en passant the captured pawn isn't on the to square, so we have to remove it separately
    if (isEnpassant(move))
        occupied ^= 1ULL << (pos->side == WHITE ? to + 8 : to - 8);

    Bitboard attackers = AttacksTo(pos, to, occupied);

    Bitboard bishops = getPieceBB(pos, BISHOP) | getPieceBB(pos, QUEEN);
    Bitboard rooks = getPieceBB(pos, ROOK) | getPieceBB(pos, QUEEN);

    int side = Color[attacker] ^ 1;

    const Bitboard whitePinned = pos->getPinnedMask(WHITE);
    const Bitboard blackPinned = pos->getPinnedMask(BLACK);
    const Bitboard pinnedPieces = whitePinned | blackPinned;

    // allow limited movement for pinned pieces, as long as they move along the axis they are pinned on (diagonal counts as an axis) OR they capture the pinning piece
    const Bitboard whiteRay = RayBetween(KingSQ(pos, WHITE), to) | 1ULL << to;
    const Bitboard blackRay = RayBetween(KingSQ(pos, BLACK), to) | 1ULL << to;

    // mask out pinned pieces from attackers unless they can move over one axis
    const Bitboard allowed = ~pinnedPieces | (whitePinned & whiteRay) | (blackPinned & blackRay);

    // Make captures until one side runs out, or fail to beat threshold
    while (true) {
        // Remove used pieces from attackers
        attackers &= occupied;

        Bitboard myAttackers = attackers & pos->Occupancy(side) & allowed;
        if (!myAttackers) {
            break;
        }

        // Pick next least valuable piece to capture with
        int pt;
        for (pt = PAWN; pt < KING; ++pt)
            if (myAttackers & getPieceBB(pos, pt))
                break;

        side ^= 1;

        value = -value - 1 - SEEValue[pt];

        // Value beats threshold, or can't beat threshold (negamaxed)
        if (value >= 0) {
            if (pt == KING && (attackers & pos->Occupancy(side)))
                side ^= 1;
            break;
        }
        // Remove the used piece from occupied
        occupied ^= 1ULL << (GetLsbIndex(myAttackers & pos->getPieceColorBB(pt, side ^ 1)));

        if (pt == PAWN || pt == BISHOP || pt == QUEEN)
            attackers |= getBishopAttacks(to, occupied) & bishops;
        if (pt == ROOK || pt == QUEEN)
            attackers |= getRookAttacks(to, occupied) & rooks;
    }

    return side != Color[attacker];
}

Move GetBestMove() {
    return pvTable.pvArray[0][0];
}

// Starts the search process, this is ideally the point where you can start a multithreaded search
void RootSearch(int depth, ThreadData* td, UciOptions* options) {
    // Init a thread_data object for each helper thread that doesn't have one already
    for (int i = threads_data.size(); i < options->Threads - 1; i++) {
        threads_data.emplace_back();
        threads_data.back().id = i + 1;
    }

    // Init thread_data objects
    for (size_t i = 0; i < threads_data.size(); i++) {
        threads_data[i].info = td->info;
        threads_data[i].pos = td->pos;
        threads_data[i].keyHistory = td->keyHistory;
    }

    // Start Threads-1 helper search threads
    for (int i = 0; i < options->Threads - 1; i++)
        threads.emplace_back(SearchPosition, 1, depth, &threads_data[i], options);

    // MainThread search
    SearchPosition(1, depth, td, options);
    // Stop helper threads before returning the best move
    StopHelperThreads();
    // Print final bestmove found
    std::cout << "bestmove ";
    PrintMove(GetBestMove());
    std::cout << std::endl;
}

// SearchPosition is the actual function that handles the search, it sets up the variables needed for the search, calls the AspirationWindowSearch function and handles the console output
void SearchPosition(int startDepth, int finalDepth, ThreadData* td, UciOptions* options) {
    // variable used to store the score of the best move found by the search (while the move itself can be retrieved from the triangular PV table)
    int score = 0;
    int prevScore = 0;
    int averageScore = SCORE_NONE;
    int prevIdScore = SCORE_NONE;
    bool completedDepth = false;
    int bestMoveStabilityFactor = 0;
    int evalStabilityFactor = 0;
    Move previousBestMove = NOMOVE;

    // Clean the position and the search info to start search from a clean state
    ClearForSearch(td);
    UpdateTableAge();
    bool printFinalInfoString = false;
    bool shortUCI = options->shortUci;

    std::memset(td->sd.rootHistory, 0, sizeof(td->sd.rootHistory));

    // Call the Negamax function in an iterative deepening framework
    for (int currentDepth = startDepth; currentDepth <= finalDepth; currentDepth++) {
        score = AspirationWindowSearch(averageScore, currentDepth, td);
        averageScore = averageScore == SCORE_NONE ? score : (averageScore + score) / 2;

        // Only the main thread handles time related tasks
        if (td->id == 0) {
            // Keep track of how many times in a row the best move stayed the same
            if (GetBestMove() == previousBestMove) {
                bestMoveStabilityFactor = std::min(bestMoveStabilityFactor + 1, 4);
            }
            else {
                bestMoveStabilityFactor = 0;
                previousBestMove = GetBestMove();
            }

            // Keep track of eval stability
            if (score > averageScore - 10 && score < averageScore + 10) {
                evalStabilityFactor = std::min(evalStabilityFactor + 1, 4);
            }
            else {
                evalStabilityFactor = 0;
            }

            // use the previous search to adjust some of the time management parameters, do not scale movetime time controls
            if (   td->RootDepth > 7
                && td->info.timeset) {
                ScaleTm(td, bestMoveStabilityFactor, evalStabilityFactor, score, prevIdScore, td->lastSearchScore);
            }

            // check if we just cleared a depth and more than OptTime passed, or we used more than the give nodes
            if (StopEarly(&td->info) || NodesOver(&td->info))
                // Stop main-thread search
                td->info.stopped = true;
        }

        // If we stop (not at an exact depth) we print a final info string
        printFinalInfoString = td->info.stopped;

        // Print a final info string if we have to
        if (td->id == 0 && printFinalInfoString)
            PrintUciOutput(prevScore, currentDepth - 1, td, options);

        // stop calculating and return best move so far
        if (td->info.stopped)
            break;

        // If it's the main thread print the uci output
        if (td->id == 0 && (!shortUCI || currentDepth == finalDepth))
            PrintUciOutput(score, currentDepth, td, options);

        // Seldepth should only be related to the current ID loop
        td->info.seldepth = 0;
        prevScore = score;
        prevIdScore = score;
        completedDepth = true;
    }

    // Keep last completed search score for score-loss TM scaling in the next move
    if (td->id == 0 && completedDepth)
        td->lastSearchScore = prevScore;
}

int AspirationWindowSearch(int prev_eval, int depth, ThreadData* td) {
    int score;
    td->RootDepth = depth;
    SearchData* sd = &td->sd;
    SearchStack stack[MAXDEPTH + 7], *ss = stack + 6;
    // Explicitly clean stack
    for (int i = -6; i < MAXDEPTH; i++) {
        (ss + i)->move = NOMOVE;
        (ss + i)->excludedMove = NOMOVE;
        (ss + i)->searchKiller = NOMOVE;
        (ss + i)->staticEval = SCORE_NONE;
        (ss + i)->contHistEntry = &sd->contHist[PieceTo(NOMOVE)];
        (ss + i)->reduction = 0;
    }
    for (int i = 0; i < MAXDEPTH; i++) {
        (ss + i)->ply = i;
        (ss + i)->cutoffCount = 0;
        (ss + i)->contHistEntry = &sd->contHist[PieceTo(NOMOVE)];
    }
    // We set an expected window for the score at the next search depth, this window is not 100% accurate so we might need to try a bigger window and re-search the position
    int delta = aspWinDelta() + prev_eval * prev_eval / aspWinPrevevalDiv();
    // define initial alpha beta bounds
    int alpha = -MAXSCORE;
    int beta = MAXSCORE;

    // only set up the windows is the search depth is bigger or equal than Aspiration_Depth to avoid using windows when the search isn't accurate enough
    if (depth >= 3) {
        alpha = std::max(-MAXSCORE, prev_eval - delta);
        beta = std::min(prev_eval + delta, MAXSCORE);
    }

    // Stay at current depth if we fail high/low because of the aspiration windows
    while (true) {
        score = Negamax<true>(alpha, beta, depth, false, td, ss);

        // Check if more than Maxtime passed and we have to stop
        if (td->id == 0 && TimeOver(&td->info)) {
            StopHelperThreads();
            td->info.stopped = true;
            break;
        }

        // Stop calculating and return best move so far
        if (td->info.stopped) break;

        // We fell outside the window, so try again with a bigger window, since we failed low we can adjust beta to decrease the total window size
        if (score <= alpha) {
            beta = (alpha + beta) / 2;
            alpha = std::max(-MAXSCORE, score - delta);
            depth = td->RootDepth;
        }

        // We fell outside the window, so try again with a bigger window
        else if (score >= beta) {
            beta = std::min(score + delta, MAXSCORE);
            depth = std::max(depth - 1, 1);
        }
        else
            break;
        // Progressively increase how much the windows are increased by at each fail
        delta = delta * aspWinDeltaMul() / 100.0;
    }
    return score;
}

int futilityMargin(const int depth, const bool improving, const bool canIIR){
    return std::max(rfpDepthMargin() * depth - rfpImprovingMargin() * improving - rfpIIRMargin() * canIIR,
                    rfpMinMargin());
}

// Negamax alpha beta search
template <bool pvNode>
int Negamax(int alpha, int beta, int depth, const bool cutNode, ThreadData* td, SearchStack* ss) {
    // Extract data structures from ThreadData
    Position* pos = &td->pos;
    SearchData* sd = &td->sd;
    SearchInfo* info = &td->info;
    const bool mainT = td->id == 0;

    // Initialize the node
    const bool inCheck = pos->getCheckers();
    const bool rootNode = (ss->ply == 0);
    ss->moveCount = 0;
    int eval;
    int rawEval;
    int score = -MAXSCORE;
    TTEntry tte;

    const Move excludedMove = ss->excludedMove;

    // if we are in a singular search and reusing the same ss entry, we have to guard this statement otherwise the pv length will get reset
    if (mainT)
        pvTable.pvLength[ss->ply] = ss->ply;

    // Check for the highest depth reached in search to report it to the cli
    if (ss->ply > info->seldepth)
        info->seldepth = ss->ply;

    // check if more than Maxtime passed and we have to stop
    if (mainT && TimeOver(&td->info)) {
        StopHelperThreads();
        td->info.stopped = true;
        return 0;
    }

    if (info->stopped)
        return 0;

    // Check for early return conditions
    if (!rootNode) {
        // If position is a draw return a draw score
        if (IsDraw(pos, td->keyHistory))
            return (info->nodes & 2) - 1;

        // Upcoming repetition detection
        if (alpha < 0 && hasGameCycle(pos, td->keyHistory, ss->ply))
        {
            alpha = 0;
            if (alpha >= beta)
                return alpha;
        }

        // Mate distance pruning
        alpha = std::max(alpha, -MATE_SCORE + ss->ply);
        beta = std::min(beta, MATE_SCORE - ss->ply - 1);
        if (alpha >= beta)
            return alpha;

        // If we reached maxdepth we return a static evaluation of the position
        if (ss->ply >= MAXDEPTH - 1)
            return inCheck ? 0 : EvalPosition(pos, &td->FTable);
    }

    // recursion escape condition
    if (depth <= 0)
        return Quiescence<pvNode>(alpha, beta, 0, td, ss);

    // Probe the TT for useful previous search information, we avoid doing so if we are searching a singular extension
    const bool ttHit = !excludedMove && ProbeTTEntry(pos->getPoskey(), &tte);
    const int ttScore = ttHit ? ScoreFromTT(tte.score, ss->ply) : SCORE_NONE;
    const Move ttMove = ttHit ? MoveFromTT(pos, tte.move) : NOMOVE;
    const uint8_t ttBound = ttHit ? BoundFromTT(tte.ageBoundPV) : uint8_t(HFNONE);
    const uint8_t ttDepth = tte.depth;
    const auto ttEval = tte.eval;
    const auto ttAgeBoundPV = tte.ageBoundPV;
    // If we found a value in the TT for this position, and the depth is equal or greater we can return it (pv nodes are excluded)
    if (   !pvNode
        &&  ttScore != SCORE_NONE
        &&  ttDepth >= depth
        &&  cutNode == (ttScore >= beta)
        && pos->get50MrCounter() < 90
        && (ttBound & (ttScore >= beta ? HFLOWER : HFUPPER))) {
        if (ttMove && ttScore >= beta && (ss-1)->moveCount < 4 && isQuiet((ss-1)->move)) {
            if ((ss-1)->move != NOMOVE) {
                updateCHScore((ss-1), (ss-1)->move, -std::min(conthistoryTTMalusMul() * depth, conthistoryTTMalusMax()));
            }
        }
        return ttScore;
    }
    const bool ttPv = pvNode || (ttHit && FormerPV(ttAgeBoundPV));

    const bool badNode = depth >= 4 && ttBound == HFNONE;

    // clean killers and excluded move for the next ply
    (ss + 1)->excludedMove = NOMOVE;
    (ss + 1)->searchKiller = NOMOVE;
    (ss + 2)->cutoffCount = 0;

    int correction = 0;

    // If we are in check or searching a singular extension we avoid pruning before the move loop
    if (inCheck) {
        eval = rawEval = ss->staticEval = SCORE_NONE;
    }
    else if(excludedMove) {
        eval = rawEval = ss->staticEval;
    }
    // get an evaluation of the position:
    else if (ttHit) {
        // If the value in the TT is valid we use that, otherwise we call the static evaluation function
        rawEval = ttEval != SCORE_NONE ? ttEval : EvalPosition(pos, &td->FTable);
        correction = GetCorrHistAdjustment(pos, sd, ss);
        eval = ss->staticEval = adjustEval(pos,correction,  rawEval);

        // We can also use the tt score as a more accurate form of eval
        if (    ttScore != SCORE_NONE
            && (ttBound & (ttScore >= eval ? HFLOWER : HFUPPER)))
            eval = ttScore;
    }
    else {
        // If we don't have anything in the TT we have to call evalposition
        rawEval = EvalPosition(pos, &td->FTable);
        correction = GetCorrHistAdjustment(pos, sd, ss);
        eval = ss->staticEval = adjustEval(pos,correction,  rawEval);
        // Save the eval into the TT
        StoreTTEntry(pos->getPoskey(), NOMOVE, SCORE_NONE, rawEval, HFNONE, 0, pvNode, ttPv);
    }

    // Use static evaluation difference to improve quiet move ordering (~6 Elo)
    if (!inCheck && (ss - 1)->staticEval != SCORE_NONE && isQuiet((ss - 1)->move))
    {
        int bonus = std::clamp(evalHistSlope() * int((ss - 1)->staticEval + ss->staticEval),
                       evalHistMin(), evalHistMax()) + evalHistOffset();
        Move move = (ss - 1)->move;
        updateOppHHScore(pos, sd, move, bonus);
    }

    const int complexity = [&] {
        if (eval == 0 || rawEval == 0)
            return 0;
        else
            return 100 * std::abs(eval - rawEval) / std::abs(eval);
    }();

    // Improving is a very important modifier to many heuristics. It checks if our static eval has improved since our last move.
    // As we don't evaluate in check, we look for the first ply we weren't in check between 2 and 4 plies ago. If we find that
    // static eval has improved, or that we were in check both 2 and 4 plies ago, we set improving to true.
    const bool improving = [&] {
        if (inCheck)
            return false;
        else if ((ss - 2)->staticEval != SCORE_NONE)
            return ss->staticEval > (ss - 2)->staticEval;
        else if ((ss - 4)->staticEval != SCORE_NONE)
            return ss->staticEval > (ss - 4)->staticEval;
        return true;
    }();

    if (!pvNode
        && !excludedMove
        && !inCheck) {

        // Hindsight reduction
        if( depth >= 2 && (ss-1)->reduction >= 1 && (ss-1)->staticEval != SCORE_NONE && ss->staticEval + (ss-1)->staticEval >= hindsightEval()){
            depth--;
        }

        if (depth >= 2 && (ss - 1)->reduction >= 3
            && (ss - 1)->staticEval != SCORE_NONE && ss->staticEval != SCORE_NONE
            && ss->staticEval + (ss - 1)->staticEval < hindsightExtEval()) {
            depth++;
        }

        // Reverse futility pruning
        if (   depth <= 9
            && !isDecisive(eval)
            && (ttMove == NOMOVE || isTactical(ttMove))
            && eval - futilityMargin(depth, improving, badNode) >= beta)
            return ((eval - futilityMargin(depth, improving, badNode)) * rfpReturnWeight()
                    + beta * (1024 - rfpReturnWeight())) / 1024;

        // Null move pruning: If our position is so good that we can give the opponent a free move and still fail high,
        // return early. At higher depth we do a reduced search with null move pruning disabled (ie verification search)
        // to prevent falling into zugzwangs.
        if (   eval >= ss->staticEval
            && eval >= beta
            && ss->staticEval >= beta - nmpDepthMargin() * depth + nmpOffset()
            && (ss - 1)->move != NOMOVE
            && ss->ply >= td->nmpPlies
            && BoardHasNonPawns(pos, pos->side)) {

            ss->move = NOMOVE;
            const int R = 4 + depth * 100 / nmpDepthDivisor() + std::min((eval - beta) / nmpReductionEvalDivisor(), 3);
            ss->contHistEntry = &sd->contHist[PieceTo(NOMOVE)];

            TTPrefetch(keyAfter(pos, NOMOVE));
            MakeNullMove(pos, td->keyHistory);

            // Search moves at a reduced depth to find beta cutoffs.
            int nmpScore = -Negamax<false>(-beta, -beta + 1, depth - R - badNode, !cutNode, td, ss + 1);

            TakeNullMove(pos, td->keyHistory);

            // fail-soft beta cutoff
            if (nmpScore >= beta) {
                // Don't return unproven mates but still return beta
                if (isMate(nmpScore))
                    nmpScore = beta;

                // If we don't have to do a verification search just return the score
                if (td->nmpPlies || depth < 15)
                    return nmpScore;

                // Verification search to avoid zugzwangs: if we are at an high enough depth we perform another reduced search without nmp for at least nmpPlies
                td->nmpPlies = ss->ply + (depth - R) * 2 / 3;
                int verificationScore = Negamax<false>(beta - 1, beta, depth - R, false, td, ss);
                td->nmpPlies = 0;

                // If the verification search holds return the score
                if (verificationScore >= beta)
                    return nmpScore;
            }
        }
        // Razoring
        if (eval + razoringBase() + razoringCoeff() * depth < alpha)
        {
            const int razorScore = Quiescence<false>(alpha, beta, 0, td, ss);
            if (razorScore <= alpha)
                return razorScore;
        }
    }

    const int pcBeta = beta + probcutBaseMargin() - probcutImprovingOffset() * improving;
    const int pcDepth = depth - 4 - improving;
    if (  !pvNode
        && depth > 4
        && !isDecisive(beta)
        && (ttScore == SCORE_NONE || (ttBound & HFLOWER))
        && (ttScore == SCORE_NONE || ttDepth < pcDepth + 1 || ttScore >= pcBeta))
    {
        Movepicker mp;
        Move move;
        InitMP(&mp, pos, sd, ss, ttMove, pcBeta - ss->staticEval, PROBCUT, rootNode);
        while ((move = NextMove(&mp, true)) != NOMOVE) {

            if (!IsLegal(pos, move))
                continue;

            if (move == excludedMove)
                continue;

            // Speculative prefetch of the TT entry
            TTPrefetch(keyAfter(pos, move));

            ss->move = move;
            ss->contHistEntry = &sd->contHist[PieceTo(move)];

            // increment nodes count
            info->nodes++;

            // Play the move
            MakeMove<true>(move, pos, td->keyHistory);

            int pcScore = -Quiescence<false>(-pcBeta, -pcBeta + 1, 0, td, ss + 1);
            if (pcScore >= pcBeta && pcDepth > 0)
                pcScore = -Negamax<false>(-pcBeta, -pcBeta + 1, pcDepth,
                                          !cutNode, td, ss + 1);

            // Take move back
            UnmakeMove(pos, td->keyHistory);

            if (pcScore >= pcBeta) {
                StoreTTEntry(pos->getPoskey(), MoveToTT(move),
                             ScoreToTT(pcScore, ss->ply), rawEval, HFLOWER,
                             pcDepth + 1, pvNode, ttPv);
                return pcScore;
            }
        }
    }

    // IIR by Ed Schroder (That i find out about in Berserk source code)
    // http://talkchess.com/forum3/viewtopic.php?f=7&t=74769&sid=64085e3396554f0fba414404445b3120
    // https://github.com/jhonnold/berserk/blob/dd1678c278412898561d40a31a7bd08d49565636/src/search.c#L379
    if (!inCheck && badNode)
        depth -= 1;

    // old value of alpha
    const int old_alpha = alpha;
    int bestScore = -MAXSCORE;
    Move move;
    Move bestMove = NOMOVE;

    int totalMoves = 0;
    bool skipQuiets = false;
    bool ttMoveExtended = false;

    Movepicker mp;
    InitMP(&mp, pos, sd, ss, ttMove, SCORE_NONE,SEARCH, rootNode);

    // Keep track of the played quiet and noisy moves
    StackMoveList quietMoves, noisyMoves;

    // loop over moves within a movelist
    while ((move = NextMove(&mp, skipQuiets)) != NOMOVE) {

        if (move == excludedMove || !IsLegal(pos, move))
            continue;

        // Speculative prefetch of the TT entry
        TTPrefetch(keyAfter(pos, move));
        ss->moveCount = ++totalMoves;

        const bool isQuiet = !isTactical(move);

        const int moveHistory = GetHistoryScoreSearch(pos, sd, move, ss, false);
        if (   !rootNode
            && !isMated(bestScore)) {

            const int reduction = pruningReductions[isQuiet][std::min(depth, 63)][std::min(totalMoves, 63)];
            // lmrDepth is the current depth minus the reduction the move would undergo in lmr, this is helpful because it helps us discriminate the bad moves with more accuracy
            const int lmrDepth = std::max(0, depth - reduction + moveHistory / lmrDepthDivisor());

            if (!skipQuiets) {

                // Movecount pruning: if we searched enough moves and we are not in check we skip the rest
                if (totalMoves > lmp_margin[std::min(depth, 63)][improving]) {
                    skipQuiets = true;
                }

                const int futilityValue = ss->staticEval + futilityCoeff0() + futilityCoeff1() * lmrDepth;
                // Futility pruning: if the static eval is so low that even after adding a bonus we are still under alpha we can stop trying quiet moves
                if (!inCheck
                    && isQuiet
                    && lmrDepth < 13
                    && futilityValue <= alpha) {
                    if (bestScore <= futilityValue && !isDecisive(bestScore) && !isMate(futilityValue))
                        bestScore = futilityValue;
                    skipQuiets = true;
                    continue;
                }

                if(isQuiet && moveHistory < histPruningMargin() * depth) {
                    skipQuiets = true;
                    continue;
                }
            }
            int see_margin = isQuiet ? seeQuietMargin() * lmrDepth : seeNoisyMargin() * lmrDepth * lmrDepth;
            // See pruning: prune all the moves that have a SEE score that is lower than our threshold
            if (!SEE(pos, move, see_margin))
                continue;
        }

        int extension = 0;
        // Limit Extensions to try and curb search explosions
        if (ss->ply * 2 < td->RootDepth * 5) {

            // Singular Extensions
            if (   !rootNode
                &&  depth >= 6
                &&  move == ttMove
                && !excludedMove
                && (ttBound & HFLOWER)
                && !isDecisive(ttScore)
                &&  ttDepth >= depth - 3) {
                const int singularBeta = ttScore - depth * singularBetaMargin() / 1024
                                         - depth * (ttPv && !pvNode) * singularBetaTtPvMargin() / 1024;
                const int singularDepth = (depth - 1) / 2;

                ss->excludedMove = ttMove;
                const int singularScore = Negamax<false>(singularBeta - 1, singularBeta, singularDepth, cutNode, td, ss);
                ss->excludedMove = NOMOVE;

                if (singularScore < singularBeta) {
                    extension = 1;
                    ttMoveExtended = true;

                    if (   !pvNode
                        &&  singularScore < singularBeta - singularDoubleExtensionMargin()) {
                        extension = 2 + (singularScore < singularBeta - singularTripleExtensionMargin());
                        depth += depth < 10;
                    }
                }
                else if (singularScore >= beta && !isDecisive(singularScore))
                    return (singularScore * multicutWeight() + beta * (1024 - multicutWeight())) / 1024;

                // If we didn't successfully extend and our TT score is above beta reduce the search depth
                else if (ttScore >= beta)
                    extension = -2;

                // If we are expecting a fail-high both based on search states from previous plies and based on TT bound
                // but our TT move is not singular and our TT score is failing low, reduce the search depth
                else if (cutNode)
                    extension = -2;
            }
        }
        // we adjust the search depth based on potential extensions
        int newDepth = depth - 1 + extension;

        const int capturedValue = isQuiet ? 0 : SEEValue[isEnpassant(move) ? PAWN : pos->PieceOn(To(move))];

        ss->move = move;
        // Play the move
        MakeMove<true>(move, pos, td->keyHistory);
        ss->contHistEntry = &sd->contHist[PieceTo(move)];

        // increment nodes count
        info->nodes++;
        const uint64_t nodesBeforeSearch = info->nodes;
        // Conditions to consider LMR. Calculate how much we should reduce the search depth.
        if (totalMoves > 1 && depth >= 3 && (isQuiet || !ttPv)) {

            int depthReduction = reductions[isQuiet][std::min(depth, 63)][std::min(totalMoves, 63)];

            // Fuck
            if (cutNode)
                depthReduction += isQuiet ? lmrCutNode() : lmrNoisyCutNode();

            // Reduce more if we are not improving
            if (!improving)
                depthReduction += isQuiet ? lmrNotImproving() : lmrNoisyNotImproving();

            // Decrease the reduction for moves that give check
            if (pos->getCheckers())
                depthReduction -= isQuiet ? lmrCheck() : lmrNoisyCheck();

            if (isQuiet) {
                depthReduction += lmrQuietOffset();

                if (!inCheck && !isDecisive(alpha))
                    depthReduction += lmrEvalAlpha() * std::clamp(alpha - eval, -64, 96) / 128;

                // Reduce less if the move is a refutation
                if (move == mp.killer || move == mp.counter)
                    depthReduction -= lmrRefutation();

                // Reduce less if we have been on the PV
                if (ttPv)
                    depthReduction -= lmrTtPv() + cutNode * lmrTtPvCutNode();

                if (complexity > lmrComplexityThreshold())
                    depthReduction -= lmrComplexity();

                // Decrease the reduction for moves that have a good history score and increase it for moves with a bad score
                depthReduction -= moveHistory * 1024 / historyQuietLmrDivisor();
            }
            else {
                depthReduction += lmrNoisyOffset();

                // Decrease the reduction for moves that have a good history score and increase it for moves with a bad score
                depthReduction -= moveHistory * 1024 / historyNoisyLmrDivisor();

                depthReduction -= lmrCapturedValue() * capturedValue / 1024;
            }

            // hahahahaha
            if ((ss + 1)->cutoffCount > 2)
                depthReduction += lmrCutoffCount();

            if (ttMoveExtended)
                depthReduction += lmrTtMoveExtended();

            if (ttMove && isTactical(ttMove))
                depthReduction += lmrTtCapture();

            if (cutNode && !ttMove && !excludedMove)
                depthReduction += lmrNoTtMove();

            if (ttPv && ttHit && ttDepth >= depth)
                depthReduction -= lmrTtDepth();

            if (ttPv && ttScore != SCORE_NONE && ttScore <= alpha)
                depthReduction += lmrTtPvFailLow();

            if (alpha != old_alpha)
                depthReduction += lmrAlphaRaised();

            if (inCheck)
                depthReduction += lmrInCheck();

            depthReduction -= lmrCorrection() * std::abs(correction) / 128;
            depthReduction -= lmrMoveCount() * totalMoves;

            // Scale up reductions for expected all-nodes
            if (!cutNode && !pvNode)
                depthReduction += depthReduction * lmrAllNode() / (256 * depth + 256);

            depthReduction /= 1024;

            // clamp the reduced depth so that we can't drop into Qsearch and to only allow a minor extension
            int reducedDepth = std::max(1, std::min(newDepth - depthReduction, newDepth))  + pvNode;

            // search current move with reduced depth:
            ss->reduction = static_cast<int16_t >(depthReduction);
            score = -Negamax<false>(-alpha - 1, -alpha, reducedDepth, true, td, ss + 1);
            ss->reduction = 0;

            // if we failed high on a reduced node we'll search with a reduced window and full depth
            if (score > alpha && newDepth > reducedDepth) {
                // Based on the value returned by our reduced search see if we should search deeper or shallower,
                // this is an exact yoink of what SF does and frankly i don't care lmao
                const bool doDeeperSearch = score > (bestScore + doDeeperBaseMargin() + doDeeperDepthMul() * newDepth / 100);
                const bool doShallowerSearch = score < (bestScore + doShallowerDepthMul() * newDepth / 100 + doShallowerBaseMargin());
                newDepth += doDeeperSearch - doShallowerSearch;
                if (newDepth > reducedDepth)
                    score = -Negamax<false>(-alpha - 1, -alpha, newDepth, !cutNode, td, ss + 1);

                int bonus = score > alpha ? history_bonus(depth) * lmrResearchBonusScale() / 1024
                                          : -history_malus(depth) * lmrResearchMalusScale() / 1024;
                updateCHScore(ss, move, bonus);
            }
        }
        // If we skipped LMR and this isn't the first move of the node we'll search with a reduced window and full depth
        else if (!pvNode || totalMoves > 1) {
            score = -Negamax<false>(-alpha - 1, -alpha, newDepth, !cutNode, td, ss + 1);
        }

        // PV Search: Search the first move and every move that beat alpha with full depth and a full window
        if (pvNode && (totalMoves == 1 || score > alpha))
            score = -Negamax<true>(-beta, -alpha, newDepth, false, td, ss + 1);

        // take move back
        UnmakeMove(pos, td->keyHistory);
        if (mainT && rootNode)
            nodeSpentTable[FromTo(move)] += info->nodes - nodesBeforeSearch;

        if (info->stopped)
            return 0;

        // If the score of the current move is the best we've found until now
        if (score > bestScore) {
            // Update what the best score is
            bestScore = score;

            // Found a better move that raised alpha
            if (score > alpha) {
                bestMove = move;

                if (pvNode && mainT) {
                    // Update the pv table
                    pvTable.pvArray[ss->ply][ss->ply] = move;
                    for (int nextPly = ss->ply + 1; nextPly < pvTable.pvLength[ss->ply + 1]; nextPly++) {
                        pvTable.pvArray[ss->ply][nextPly] = pvTable.pvArray[ss->ply + 1][nextPly];
                    }
                    pvTable.pvLength[ss->ply] = pvTable.pvLength[ss->ply + 1];
                }

                if (score >= beta) {
                    ss->cutoffCount++;
                    // If the move that caused the beta cutoff is quiet we have a killer move
                    if (isQuiet) {
                        ss->searchKiller = bestMove;

                        // Save counterMoves
                        if (ss->ply >= 1)
                            sd->counterMoves[FromTo((ss - 1)->move)] = move;
                    }
                    // Update the history heuristics based on the new best move
                    UpdateHistories(pos, sd, ss, depth + (eval <= alpha), bestMove, &quietMoves, &noisyMoves, rootNode);

                    // node (move) fails high
                    break;
                }
                // Update alpha iff alpha < beta
                alpha = score;
            }
        }
        // Add any searched move to the matching list
        if (isQuiet)
            quietMoves.addMove(move);
        else
            noisyMoves.addMove(move);
    }

    // We don't have any legal moves to make in the current postion. If we are in singular search, return -infinite.
    // Otherwise, if the king is in check, return a mate score, assuming closest distance to mating position.
    // If we are in neither of these 2 cases, it is stalemate.
    if (totalMoves == 0) {
        return excludedMove ? -MAXSCORE
             :      inCheck ? -MATE_SCORE + ss->ply
                            : 0;
    }
    // Set the TT bound based on whether we failed high or raised alpha
    int bound = bestScore >= beta ? HFLOWER : alpha != old_alpha ? HFEXACT : HFUPPER;

    if (    !inCheck
        && (!bestMove || !isTactical(bestMove))
        &&  !(bound == HFLOWER && bestScore <= ss->staticEval)
        &&  !(bound == HFUPPER && bestScore >= ss->staticEval)) {
        updateCorrHistScore(pos, sd, ss, depth, bestScore - ss->staticEval);
    }

    if (!excludedMove) {
        StoreTTEntry(pos->getPoskey(), MoveToTT(bestMove), ScoreToTT(bestScore, ss->ply), rawEval, bound, depth, pvNode, ttPv);
    }

    return bestScore;
}

// Quiescence search to avoid the horizon effect
template <bool pvNode>
int Quiescence(int alpha, int beta, int depth, ThreadData* td, SearchStack* ss) {
    Position* pos = &td->pos;
    SearchData* sd = &td->sd;
    SearchInfo* info = &td->info;
    const bool inCheck = pos->getCheckers();
    // tte is an TT entry, it will store the values fetched from the TT
    TTEntry tte;
    int bestScore;
    int rawEval;

    // check if more than Maxtime passed and we have to stop
    if (td->id == 0 && TimeOver(&td->info)) {
        StopHelperThreads();
        td->info.stopped = true;
        return 0;
    }

    // If we reached maxdepth we return a static evaluation of the position
    if (ss->ply >= MAXDEPTH - 1)
        return inCheck ? 0 : EvalPosition(pos,&td->FTable);

    // Upcoming repetition detection
    if (alpha < 0 && hasGameCycle(pos, td->keyHistory, ss->ply))
    {
        alpha = 0;
        if (alpha >= beta)
            return alpha;
    }

    if (info->stopped)
        return 0;

    // ttHit is true if and only if we find something in the TT
    const bool ttHit = ProbeTTEntry(pos->getPoskey(), &tte);
    const int ttScore = ttHit ? ScoreFromTT(tte.score, ss->ply) : SCORE_NONE;
    const Move ttMove = ttHit ? MoveFromTT(pos, tte.move) : NOMOVE;
    const uint8_t ttBound = ttHit ? BoundFromTT(tte.ageBoundPV) : uint8_t(HFNONE);
    // If we found a value in the TT for this position, we can return it (pv nodes are excluded)
    if (   !pvNode
        &&  ttScore != SCORE_NONE
        && (ttBound & (ttScore >= beta ? HFLOWER : HFUPPER)))
        return ttScore;

    const bool ttPv = pvNode || (ttHit && FormerPV(tte.ageBoundPV));

    if (inCheck) {
        rawEval = ss->staticEval = SCORE_NONE;
        bestScore = -MAXSCORE;
    }
    else{
        // If we have a ttHit with a valid eval use that
        if (ttHit) {
            // If the value in the TT is valid we use that, otherwise we call the static evaluation function
            rawEval = tte.eval != SCORE_NONE ? tte.eval : EvalPosition(pos, &td->FTable);
            auto correction = GetCorrHistAdjustment(pos, sd, ss);
            bestScore = ss->staticEval = adjustEval(pos,correction,  rawEval);

            // We can also use the TT score as a more accurate form of eval
            if (    ttScore != SCORE_NONE
                    && (ttBound & (ttScore >= bestScore ? HFLOWER : HFUPPER)))
                bestScore = ttScore;
        }
            // If we don't have any useful info in the TT just call Evalpos
        else {
            rawEval = EvalPosition(pos, &td->FTable);
            auto correction = GetCorrHistAdjustment(pos, sd, ss);
            bestScore = ss->staticEval = adjustEval(pos,correction,  rawEval);
            StoreTTEntry(pos->getPoskey(), NOMOVE, SCORE_NONE, rawEval, HFNONE, 0, false, ttPv);
        }

        // Stand pat
        if (bestScore >= beta) {
            if (!isDecisive(beta) && !isDecisive(bestScore))
                return (bestScore * qsStandPatWeight() + beta * (1024 - qsStandPatWeight())) / 1024;
            return bestScore;
        }

        // Adjust alpha based on eval
        alpha = std::max(alpha, bestScore);
    }

    Movepicker mp;
    // If we aren't in check we generate just the captures, otherwise we generate all the moves
    InitMP(&mp, pos, sd, ss, ttMove, SCORE_NONE,QSEARCH, false);

    Move bestmove = NOMOVE;
    Move move;
    int totalMoves = 0;

    // loop over moves within the movelist
    while ((move = NextMove(&mp, !isMated(bestScore))) != NOMOVE) {

        if (info->stopped)
            return 0;

        if (!IsLegal(pos, move))
            continue;

        totalMoves++;

        // Futility pruning. If static eval is far below alpha, only search moves that win material.
        if (!isMated(bestScore)) {
            const int futilityBase = ss->staticEval + qsBaseFutility();
            if (!inCheck && futilityBase <= alpha && !SEE(pos, move, 1)) {
                bestScore = std::max(futilityBase, bestScore);
                continue;
            }

            if (!SEE(pos, move, qsSEEmargin())) {
                continue;
            }
        }
        // Speculative prefetch of the TT entry
        TTPrefetch(keyAfter(pos, move));
        ss->move = move;
        // Play the move
        MakeMove<true>(move, pos, td->keyHistory);
        // increment nodes count
        info->nodes++;
        // Call Quiescence search recursively
        const int score = -Quiescence<pvNode>(-beta, -alpha, depth - 1, td, ss + 1);

        // take move back
        UnmakeMove(pos, td->keyHistory);

        if (info->stopped)
            return 0;

        // If the score of the current move is the best we've found until now
        if (score > bestScore) {
            // Update  what the best score is
            bestScore = score;

            // if the score is better than alpha update our best move
            if (score > alpha) {
                bestmove = move;

                // if the score is better than or equal to beta break the loop because we failed high
                if (score >= beta)
                    break;

                // Update alpha iff alpha < beta
                alpha = score;
            }
        }
    }

    // return mate score (assuming closest distance to mating position)
    if (totalMoves == 0 && inCheck) {
        return -MATE_SCORE + ss->ply;
    }

    if (bestScore >= beta && !isDecisive(bestScore) && !isDecisive(beta))
        bestScore = (bestScore * qsReturnWeight() + beta * (1024 - qsReturnWeight())) / 1024;

    // Set the TT bound based on whether we failed high, for qsearch we never use the exact bound
    int bound = bestScore >= beta ? HFLOWER : HFUPPER;

    StoreTTEntry(pos->getPoskey(), MoveToTT(bestmove), ScoreToTT(bestScore, ss->ply), rawEval, bound, 0, pvNode, ttPv);

    return bestScore;
}
