#include "bitboard.h"
#include "makemove.h"
#include "ttable.h"
#include "position.h"
#include "init.h"
#include "attack.h"

void inline HashKey(ZobristKey& originalKey , ZobristKey key) {
    originalKey ^= key;
}

// Remove a piece from a square
void ClearPiece(const int piece, const int from, Position* pos) {
    assert(piece != EMPTY);
    const int color = Color[piece];
    pop_bit(pos->state().bitboards[piece], from);
    pop_bit(pos->state().occupancies[color], from);
    pos->state().pieces[from] = EMPTY;
    HashKey(pos->state().posKey, PieceKeys[piece][from]);
    if(GetPieceType(piece) == PAWN)
        HashKey(pos->state().pawnKey, PieceKeys[piece][from]);
    else if(Color[piece] == WHITE)
        HashKey(pos->state().whiteNonPawnKey, PieceKeys[piece][from]);
    else
        HashKey(pos->state().blackNonPawnKey, PieceKeys[piece][from]);
}

void AddPiece(const int piece, const int to, Position* pos) {
    assert(piece != EMPTY);
    const int color = Color[piece];
    set_bit(pos->state().bitboards[piece], to);
    set_bit(pos->state().occupancies[color], to);
    pos->state().pieces[to] = piece;
    HashKey(pos->state().posKey, PieceKeys[piece][to]);
    if(GetPieceType(piece) == PAWN)
        HashKey(pos->state().pawnKey, PieceKeys[piece][to]);
    else if(Color[piece] == WHITE)
        HashKey(pos->state().whiteNonPawnKey, PieceKeys[piece][to]);
    else
        HashKey(pos->state().blackNonPawnKey, PieceKeys[piece][to]);
}

template <bool ComputeXrays = true>
void ClearPieceNNUE(const int piece, const int from, Position* pos) {
    ClearPiece(piece, from, pos);
    auto &psqt = pos->psqtAccumulator();
    psqt.removed[psqt.removedCount++] = {static_cast<uint8_t>(piece), static_cast<Square>(from)};
    NNUE::recordPieceThreats<false, ComputeXrays>(pos, piece, from, pos->threatAccumulator());
}

template <bool ComputeXrays = true>
void AddPieceNNUE(const int piece, const int to, Position* pos) {
    auto &psqt = pos->psqtAccumulator();
    psqt.added[psqt.addedCount++] = {static_cast<uint8_t>(piece), static_cast<Square>(to)};
    NNUE::recordPieceThreats<true, ComputeXrays>(pos, piece, to, pos->threatAccumulator());
    AddPiece(piece, to, pos);
}

void ReplacePieceNNUE(const int piece, const int to, Position* pos) {
    const int captured = pos->PieceOn(to);
    assert(captured != EMPTY && GetPieceType(captured) != KING);
    // The destination stays occupied, so no slider ray opens or closes through it.
    ClearPieceNNUE<false>(captured, to, pos);
    AddPieceNNUE<false>(piece, to, pos);
}

void MovePieceNNUE(const int piece, const int from, const int to, Position* pos) {
    ClearPieceNNUE(piece, from, pos);
    AddPieceNNUE(piece, to, pos);
}

void MovePiece(const int piece, const int from, const int to, Position* pos) {
    ClearPiece(piece, from, pos);
    AddPiece(piece, to, pos);
}

void UpdateCastlingPerms(Position* pos, int source_square, int target_square) {
    // Xor the old castling key from the zobrist key
    HashKey(pos->state().posKey, CastleKeys[pos->getCastlingPerm()]);
    pos->state().castlePerm &= pos->castlingRightsMask[source_square];
    pos->state().castlePerm &= pos->castlingRightsMask[target_square];
    // Xor the new one
    HashKey(pos->state().posKey, CastleKeys[pos->getCastlingPerm()]);
}

inline void resetEpSquare(Position* pos) {
    if (pos->getEpSquare() != no_sq) {
        HashKey(pos->state().posKey, enpassant_keys[pos->getEpSquare()]);
        pos->state().enPas = no_sq;
    }
}

void MakeCastle(const Move move, Position* pos) {
    // parse move
    const Square sourceSquare = From(move);
    const Square targetSquare = To(move);
    const int piece = Piece(move);
    const bool kingSide = GetMovetype(move) == static_cast<int>(Movetype::KSCastle);
    const int castleRight = pos->side == WHITE ? kingSide ? WKCA : WQCA : kingSide ? BKCA : BQCA;
    const Square rookSourceSquare = pos->getCastlingRookSquare(castleRight);
    const Square rookTargetSquare = pos->side == WHITE ? kingSide ? f1 : d1 : kingSide ? f8 : d8;

    // Move both pieces after clearing their original squares, which handles overlapping Chess960 paths.
    ClearPieceNNUE(piece, sourceSquare, pos);
    ClearPieceNNUE(GetPiece(ROOK, pos->side), rookSourceSquare, pos);
    AddPieceNNUE(piece, targetSquare, pos);
    AddPieceNNUE(GetPiece(ROOK, pos->side), rookTargetSquare, pos);
    resetEpSquare(pos);
    UpdateCastlingPerms(pos, sourceSquare, targetSquare);
}

void MakeEp(const Move move, Position* pos) {
    pos->state().fiftyMove = 0;

    // parse move
    const Square sourceSquare = From(move);
    const Square targetSquare = To(move);
    const int piece = Piece(move);
    const int SOUTH = pos->side == WHITE ? 8 : -8;

    const int pieceCap = GetPiece(PAWN, pos->side ^ 1);
    const int capturedPieceLocation = targetSquare + SOUTH;
    ClearPieceNNUE(pieceCap, capturedPieceLocation, pos);

    // Remove the piece fom the square it moved from
    ClearPieceNNUE(piece, sourceSquare, pos);
    // Set the piece to the destination square
    AddPieceNNUE(piece, targetSquare, pos);

    // Reset EP square
    assert(pos->getEpSquare() != no_sq);
    HashKey(pos->state().posKey, enpassant_keys[pos->getEpSquare()]);
    pos->state().enPas = no_sq;
}

void MakePromo(const Move move, Position* pos, const bool capture) {
    pos->state().fiftyMove = 0;

    // parse move
    const Square sourceSquare = From(move);
    const Square targetSquare = To(move);
    const int piece = Piece(move);
    const int promotedPiece = GetPiece(getPromotedPiecetype(move), pos->side);
    // Remove the piece fom the square it moved from
    ClearPieceNNUE(piece, sourceSquare, pos);

    if (capture)
        ReplacePieceNNUE(promotedPiece, targetSquare, pos);
    else
        AddPieceNNUE(promotedPiece, targetSquare, pos);

    resetEpSquare(pos);

    UpdateCastlingPerms(pos, sourceSquare, targetSquare);
}

void MakeQuiet(const Move move, Position* pos) {
    // parse move
    const Square sourceSquare = From(move);
    const Square targetSquare = To(move);
    const int piece = Piece(move);

    // if a pawn was moved or a capture was played reset the 50 move rule counter
    if (GetPieceType(piece) == PAWN)
        pos->state().fiftyMove = 0;

    MovePieceNNUE(piece,sourceSquare,targetSquare,pos);

    resetEpSquare(pos);

    UpdateCastlingPerms(pos, sourceSquare, targetSquare);
}

void MakeCapture(const Move move, Position* pos) {
    // parse move
    const Square sourceSquare = From(move);
    const Square targetSquare = To(move);
    const int piece = Piece(move);

    pos->state().fiftyMove = 0;

    ClearPieceNNUE(piece, sourceSquare, pos);
    ReplacePieceNNUE(piece, targetSquare, pos);

    resetEpSquare(pos);

    UpdateCastlingPerms(pos, sourceSquare, targetSquare);
}

void MakeDP(const Move move, Position* pos)
{   pos->state().fiftyMove = 0;

    // parse move
    const Square sourceSquare = From(move);
    const Square targetSquare = To(move);
    const int piece = Piece(move);

    MovePieceNNUE(piece,sourceSquare,targetSquare, pos);

    resetEpSquare(pos);

    // Add new ep square
    const int SOUTH = pos->side == WHITE ? 8 : -8;
    int epSquareCandidate = targetSquare + SOUTH;
    if(!(getPawnAttacks(epSquareCandidate, pos->side) & pos->getPieceColorBB(PAWN, pos->side ^ 1)))
        epSquareCandidate = no_sq;
    pos->state().enPas = epSquareCandidate;
    if(pos->getEpSquare() != no_sq)
    HashKey(pos->state().posKey, enpassant_keys[pos->getEpSquare()]);
}

template void MakeMove<true>(const Move move, Position* pos, std::vector<ZobristKey>& keyHistory);
template void MakeMove<false>(const Move move, Position* pos, std::vector<ZobristKey>& keyHistory);

// make move on chess board
template <bool UPDATE>
void MakeMove(const Move move, Position* pos, std::vector<ZobristKey>& keyHistory) {
    if constexpr (UPDATE) {
        pos->history.push(pos->state());
    }

    pos->psqtAccumulator().reset(!UPDATE);
    pos->threatAccumulator().reset(!UPDATE);

    // Store position key in the array of searched position
    keyHistory.emplace_back(pos->getPoskey());

    // parse move flag
    const bool capture = isCapture(move);
    const bool doublePush = isDP(move);
    const bool enpass = isEnpassant(move);
    const bool castling = isCastle(move);
    const bool promotion = isPromo(move);
    // increment fifty move rule counter
    pos->state().fiftyMove++;
    pos->state().plyFromNull++;
    pos->state().hisPly++;

    if(castling){
        MakeCastle(move,pos);
    }
    else if(doublePush){
        MakeDP(move,pos);
    }
    else if(enpass){
        MakeEp(move,pos);
    }
    else if(promotion){
        MakePromo(move,pos, capture);
    }
    else if(!capture){
        MakeQuiet(move,pos);
    }
    else {
        MakeCapture(move, pos);
    }

    pos->ChangeSide();
    // Xor the new side into the key
    HashKey(pos->state().posKey, SideKey);
    // Update pinmasks and checkers
    UpdatePinsAndCheckers(pos);

    // Each king square has a distinct PSQT bucket and mirror combination.
    if (GetPieceType(Piece(move)) == KING && From(move) != To(move))
        pos->psqtAccumulator().needsRefresh[Color[Piece(move)]] = true;

    if (GetPieceType(Piece(move)) == KING && (get_file[From(move)] > 3) != (get_file[To(move)] > 3))
        pos->threatAccumulator().needsRefresh[Color[Piece(move)]] = true;

    // Make sure a freshly generated zobrist key matches the one we are incrementally updating
    assert(pos->getPoskey() == GeneratePosKey(pos));
    assert(pos->state().pawnKey == GeneratePawnKey(pos));
}

void UnmakeMove(Position* pos, std::vector<ZobristKey>& keyHistory) {
    pos->history.pop();
    pos->ChangeSide();
    keyHistory.pop_back();
}

// MakeNullMove handles the playing of a null move (a move that doesn't move any piece)
void MakeNullMove(Position* pos, std::vector<ZobristKey>& keyHistory) {
    pos->history.push(pos->state());

    // A null move changes no pieces, so both accumulators inherit the parent values.
    pos->psqtAccumulator().reset(false);
    pos->threatAccumulator().reset(false);

    // Store position key in the array of searched position
    keyHistory.emplace_back(pos->getPoskey());
    resetEpSquare(pos);
    pos->ChangeSide();
    HashKey(pos->state().posKey, SideKey);

    pos->state().hisPly++;
    pos->state().fiftyMove++;
    pos->state().plyFromNull = 0;

    // we haven't moved any piece, so pins stay unchanged, as far as checkers for the opponent's side:
    // if the opponent was in check before we could play this move we would've won, so they weren't
    // that can't change after a nullmove, therefore do not update pins and checkers
}

// Take back a null move
void TakeNullMove(Position* pos,  std::vector<ZobristKey>& keyHistory) {
    pos->history.pop();
    pos->ChangeSide();
    keyHistory.pop_back();
}
