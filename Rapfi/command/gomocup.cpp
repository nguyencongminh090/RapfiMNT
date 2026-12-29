/*
 *  Rapfi, a Gomoku/Renju playing engine supporting piskvork protocol.
 *  Copyright (C) 2022  Rapfi developers
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "../config.h"
#include "../core/iohelper.h"
#include "../core/utils.h"
#include "../database/dbconfig.h"
#include "../eval/eval.h"
#include "../eval/evalconfig.h"
#include "../eval/evaluator.h"
#include "../game/board.h"
#ifdef AB_TUNING
    #include "../search/ab/tuning.h"
#endif
#include "../search/hashtable.h"
#include "../search/movepick.h"
#include "../search/opening.h"
#include "../search/searchconfig.h"
#include "../search/searcher.h"
#include "../search/searchthread.h"
#include "../tuning/tunemap.h"
#include "command.h"
#include "dbcommand.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <unordered_set>

#ifdef MULTI_THREADING
    #include <mutex>
    #include <thread>

static std::mutex protocolMutex;
#endif

using namespace Database;

using Command::checkLastMoveIsNotPass;
using Command::parseLegalCoord;
using Command::readCoord;
using Command::readPathFromInput;
using Command::skipPosition;

namespace Command::GomocupProtocol {

std::unique_ptr<Board>        board;
Search::SearchOptions         options;
bool                          GUIMode   = false;
std::atomic_bool              thinking  = false;
std::atomic_bool              exiting   = false;
std::optional<CandidateRange> candRange = std::nullopt;

// SEARCH-25, adapted from upstream Rapfi 17e9e7d (2026-12-28).
// A pending increment can precede setup. A balance belongs to just one dispatch.
std::optional<Time> pendingIncrement;
Time                freshBalance  = 0;
bool                explicitDepth = false;  // Depth options persist across START.

void sendActionAndUpdateBoard(ActionType action, Pos bestMove)
{
    if (action == ActionType::Move) {
        board->move(options.rule, bestMove);
        std::cout << CoordText {bestMove, board->size(), Config::GeneralCfg.ioCoordMode} << std::endl;
    }
    else if (action == ActionType::Move2) {
        Pos move1 = Search::Engine.main()->rootMoves[0].pv[0];
        Pos move2 = Search::Engine.main()->rootMoves[0].pv[1];
        board->move(options.rule, move1);
        board->move(options.rule, move2);
        std::cout << CoordText {move1, board->size(), Config::GeneralCfg.ioCoordMode} << ' '
                  << CoordText {move2, board->size(), Config::GeneralCfg.ioCoordMode} << std::endl;
    }
    else if (action == ActionType::Swap) {
        std::cout << "SWAP" << std::endl;
    }
    else if (action == ActionType::Swap2PutTwo) {
        if (Search::Engine.isTerminating())
            return;

        options.swapable    = false;
        options.balanceMode = Search::SearchOptions::BALANCE_TWO;
        Search::Engine.startThinking(*board, options, false, []() {
            Pos move1 = Search::Engine.main()->rootMoves[0].pv[0];
            Pos move2 = Search::Engine.main()->rootMoves[0].pv[1];
            std::cout << CoordText {move1, board->size(), Config::GeneralCfg.ioCoordMode} << ' '
                      << CoordText {move2, board->size(), Config::GeneralCfg.ioCoordMode} << std::endl;
        });
    }
}

void think(Board                             &board,
           std::optional<Time>                playReceived,  // nullopt for analysis
           uint16_t                           multiPV     = 1,
           Search::SearchOptions::BalanceMode balanceMode = Search::SearchOptions::BALANCE_NONE,
           bool                               swapable    = false,
           bool                               disableOpeningQuery = false)
{
    if (pendingIncrement) {
        options.increment = *pendingIncrement;
        pendingIncrement.reset();
    }
    options.gameBalance = playReceived && !swapable && !explicitDepth && !candRange
                              ? freshBalance
                              : 0;
    freshBalance = 0;

    options.multiPV             = multiPV;
    options.balanceMode         = balanceMode;
    options.swapable            = swapable;
    options.disableOpeningQuery = disableOpeningQuery;
    if (balanceMode == Search::SearchOptions::BALANCE_NONE)
        options.balanceBias = 0;

    // In VCN mode the side to move is always the attacker
    if (options.vcnMode.enabled())
        options.vcnMode.attacker = board.sideToMove();

    // If threads are pondering, stop them now and wait for them to finish.
    // This must precede the config reload below: loadConfig quiesces the
    // search threads without signaling them to stop.
    if (Search::Engine.ctx.inPonder) {
        Search::Engine.stopThinking();
        Search::Engine.waitForIdle();
    }

    if (Config::GeneralCfg.reloadConfigEachMove)
        loadConfig(true, &options, board.size());

    if (!Search::TimeCfg.chargeSetup || explicitDepth || candRange || swapable)
        playReceived.reset();

    thinking = true;
    Search::Engine.startThinking(board, options, false, [startTime = now()]() {
        // This callback runs on the main search thread while the protocol
        // thread may be reading commands. Hold protocolMutex over the whole
        // callback: `thinking` only becomes false under the lock, so once the
        // protocol thread observes it false and acquires the lock, the shared
        // options and board are fully settled and any ponder search has been
        // started. This orders the ponder startup before any later stop
        // request or board reallocation issued by a protocol command.
#ifdef MULTI_THREADING
        std::lock_guard<std::mutex> lock(protocolMutex);
#endif

        // Clear `thinking` before the result is printed. A client may answer
        // the move at once (e.g. with the next BOARD); the protocol thread
        // must then see the flag false and wait on protocolMutex, not drop
        // that command as "received while thinking" (CMD-01).
        thinking = false;
        sendActionAndUpdateBoard(Search::Engine.ctx.resultAction, Search::Engine.ctx.bestMove);

        // Subtract used match time
        Time usedTime = now() - Search::Engine.ctx.playOrigin.value_or(startTime);
        if (options.timeLimit && options.matchTime > 0
            && options.timeLeft != std::numeric_limits<Time>::max())
            options.timeLeft = options.timeLeft > usedTime ? options.timeLeft - usedTime : 0;

        // Start pondering search if needed. The global board is re-fetched
        // under the lock (it cannot be reallocated while we hold it), and no
        // ponder search may start once the protocol loop is exiting, as
        // nothing would stop it. Pondering requires a worker thread: in a
        // single-threaded build the ponder search would run synchronously on
        // the protocol thread and could never receive a stop command.
#ifdef MULTI_THREADING
        if (Search::Engine.ctx.startPonderAfterThinking && !exiting)
            Search::Engine.startThinking(*GomocupProtocol::board, options, true);
#endif
    }, playReceived);
}

void setGUIMode()
{
    MESSAGEL("Rapfi " << getVersionInfo());
    MESSAGEL("INFO MAX_THREAD_NUM 256");
    MESSAGEL("INFO MAX_HASH_SIZE 30");
    GUIMode = true;
    if (Config::GeneralCfg.messageMode == MsgMode::BRIEF)
        Config::GeneralCfg.messageMode = MsgMode::NORMAL;
}

/// True if nothing but blanks is left in `in`, which holds the arguments of one input line.
bool atLineEnd(std::istream &in)
{
    return (in >> std::ws).eof();
}

/// Reads the last argument of a line: one integer in [min, max] with nothing after it.
/// `value` is written on success only.
template <typename T>
bool readInteger(std::istream &in,
                 T            &value,
                 int64_t       min = std::numeric_limits<T>::min(),
                 int64_t       max = std::numeric_limits<T>::max())
{
    int64_t number;
    if (!(in >> number) || !atLineEnd(in) || number < min || number > max)
        return false;
    value = static_cast<T>(number);
    return true;
}

/// INFO handler. A bad value is reported here, once, and leaves the option unchanged.
void getOption(std::istream &in)
{
    std::string token, str;
    int64_t     val;

    if (!(in >> token)) {
        ERRORL("INFO needs an option name.");
        return;
    }

    auto reject = [&] { ERRORL("Invalid value for INFO " << token << "."); };

    using TuneResult = Tuning::TuneMap::ReadResult;
    switch (Tuning::TuneMap::tryReadOption(token, in)) {
    case TuneResult::Updated: return;
    case TuneResult::InvalidValue: return reject();
    case TuneResult::UnknownName: break;
    }

    upperInplace(token);

    if (token == "TIMEOUT_TURN") {
        if (!readInteger(in, val))
            return reject();
        options.setTimeControl(val, options.matchTime);
        if (GUIMode && options.matchTime == 100000000 && options.turnTime == 2000000)
            options.timeLimit = false;
    }
    else if (token == "TIMEOUT_MATCH") {
        if (!readInteger(in, val))
            return reject();
        options.setTimeControl(options.turnTime, val);
        if (GUIMode && options.matchTime == 100000000 && options.turnTime == 2000000)
            options.timeLimit = false;
    }
    else if (token == "TIME_LEFT") {
        if (!readInteger(in, val))
            return reject();
        if (val == 2147483647)  // unlimited match time specificed in the protocol
            options.timeLeft = std::numeric_limits<Time>::max();
        else
            options.timeLeft = val;
        freshBalance = options.timeLeft;
    }
    else if (token == "TIME_INCREMENT") {
        if (!readInteger(in, val))
            return reject();
        pendingIncrement = std::max<Time>(0, val);
    }
    else if (token == "MAX_MEMORY" || token == "HASH_SIZE" /* Yixin-Board Extension*/) {
        if (!readInteger(in, val, 0) || uint64_t(val) >= SIZE_MAX)
            return reject();

        if (token == "MAX_MEMORY") {
            options.maxMemoryBytes = val ? size_t(val) : 350 * 1024 * 1024;
            options.hashLimitKB    = SIZE_MAX;
            if (val
                && (val < 10 * 1024 * 1024
                    || options.maxMemoryBytes / (1024 * 1024)
                           < Config::GeneralCfg.memoryReservedMB[options.rule.rule]))
                ERRORL("Max memory too small, might exceeds memory limits");
        }
        else
            options.hashLimitKB = size_t(val);

        setSearcherMemoryLimit(options, board ? board->size() : 15);
    }
    else if (token == "RULE") {
        if (!readInteger(in, val))
            return reject();

        const Rule prevRule    = options.rule;
        const auto prevOpening = options.rule.opRule;
        switch (val) {
        case 0: options.rule = {Rule::FREESTYLE, GameRule::FREEOPEN}; break;
        case 1: options.rule = {Rule::STANDARD, GameRule::FREEOPEN}; break;
        case 2:  // Yixin-Board Extension
        case 4: options.rule = {Rule::RENJU, GameRule::FREEOPEN}; break;
        case 5: options.rule = {Rule::FREESTYLE, GameRule::SWAP1}; break;
        case 6: options.rule = {Rule::FREESTYLE, GameRule::SWAP2}; break;
        default: ERRORL("Unknown rule id: " << val << ". Rule is unchanged."); return;
        }

        // The budgeted calculation includes the networks even for identical configured reserves.
        // Keep the legacy rule adjustment for other clients (SEARCH-03).
        if (options.maxMemoryBytes && Search::SearchCfg.budgetedPolicyCache)
            setSearcherMemoryLimit(options, board ? board->size() : 15);
        else if (Search::Engine.searcher()->getMemoryLimit() != 0
                 && Config::GeneralCfg.memoryReservedMB[prevRule]
                        != Config::GeneralCfg.memoryReservedMB[options.rule.rule]) {
            size_t maxMemSizeKB = Search::Engine.searcher()->getMemoryLimit()
                                  + Config::GeneralCfg.memoryReservedMB[prevRule] * 1024;
            size_t       reserveKB = Config::GeneralCfg.memoryReservedMB[options.rule.rule] * 1024;
            const size_t kb        = maxMemSizeKB <= reserveKB ? 1 : maxMemSizeKB - reserveKB;
            Search::Engine.searcher()->setMemoryLimit(kb);
        }

        if (prevRule != options.rule || prevOpening != options.rule.opRule)
            options.increment = options.gameBalance = freshBalance = 0;

        // Clear TT if rule is changed
        if (board && prevRule != options.rule) {
            board->newGame(options.rule);
            Search::Engine.clear(true);
        }
    }
    /////////////////////////////////////////////////
    // Yixin - Board Extension
    /////////////////////////////////////////////////
    else if (token == "MAX_DEPTH") {
        if (!readInteger(in, options.maxDepth))
            return reject();
        explicitDepth = true;
    }
    else if (token == "VCTHREAD") {
        // Yixin-Board "checkmate in global search": 0 off, 1 VCT (= VC3), 2 VC2.
        // 3 (VC4) is an extension the GUI never sends. VC5 is internal and not selectable.
        if (!readInteger(in, val))
            return reject();
        switch (val) {
        case 0: options.vcnMode.n = Search::VCNLevel::None; break;
        case 1:
            options.vcnMode.n = Search::VCNLevel::VC3;
            MESSAGEL("VCN Mode enabled: VCT (Defender passes 2 times)");
            break;
        case 2:
            options.vcnMode.n = Search::VCNLevel::VC2;
            MESSAGEL("VCN Mode enabled: VC2 (Defender passes 3 times)");
            break;
        case 3:
            options.vcnMode.n = Search::VCNLevel::VC4;
            MESSAGEL("VCN Mode enabled: VC4 (Defender passes 1 time)");
            break;
        default: ERRORL("Unknown vcthread value: " << val << ", must be 0..3."); break;
        }
    }
    else if (token == "START_DEPTH") {
        if (!readInteger(in, options.startDepth))
            return reject();
        explicitDepth = true;
    }
    else if (token == "MAX_NODE") {
        // -1 and 2^64 - 1 both mean no limit. The extraction wraps -1 to 2^64 - 1.
        uint64_t   nodes;
        const bool negative = (in >> std::ws).peek() == '-';
        if (!(in >> nodes) || !atLineEnd(in) || (negative && nodes != ULLONG_MAX))
            return reject();
        options.maxNodes = nodes == ULLONG_MAX ? 0 : nodes;
    }
    else if (token == "SHOW_DETAIL") {
        if (!readInteger(in, val))
            return reject();
        switch (val) {
        default: MESSAGEL("Unknown show_detail, setting to 0."); [[fallthrough]];
        case 0: options.infoMode = Search::SearchOptions::INFO_NONE; break;
        case 1: options.infoMode = Search::SearchOptions::INFO_REALTIME; break;
        case 2: options.infoMode = Search::SearchOptions::INFO_DETAIL; break;
        case 3: options.infoMode = Search::SearchOptions::INFO_REALTIME_AND_DETAIL; break;
        }
    }
    else if (token == "CAUTION_FACTOR") {
        if (!readInteger(in, val))
            return reject();

        auto prevCandRange = candRange;

        switch (val) {
        case 0: candRange = CandidateRange::SQUARE2; break;
        default: MESSAGEL("Unknown caution_factor, setting to 1."); [[fallthrough]];
        case 1: candRange = CandidateRange::SQUARE2_LINE3; break;
        case 2: candRange = CandidateRange::SQUARE3; break;
        case 3: candRange = CandidateRange::SQUARE3_LINE4; break;
        case 4: candRange = CandidateRange::SQUARE4; break;
        case 5: candRange = CandidateRange::FULL_BOARD; break;
        }

        // Make a new board from scratch to match the new candidate range
        if (board && (!prevCandRange.has_value() || *prevCandRange != *candRange)) {
            std::vector<Pos> tempPosition;
            for (int i = 0; i < board->ply(); i++)
                tempPosition.push_back(board->getHistoryMove(i));

            board = std::make_unique<Board>(board->size(), *candRange);
            board->newGame(options.rule);
            for (Pos p : tempPosition)
                board->move(options.rule, p);

            // Clear TT in case of some mistaken win/loss records
            Search::Engine.clear(true);
        }
    }
    else if (token == "THREAD_NUM") {
        if (!readInteger(in, val))
            return reject();
        val = std::max<int64_t>(val, 1);
        if (Search::Engine.size() != val) {
            Search::Engine.waitForIdle();
            Search::Engine.setNumThreads(val);
            if (options.maxMemoryBytes && Search::SearchCfg.budgetedPolicyCache)
                setSearcherMemoryLimit(options, board ? board->size() : 15);
        }
    }
    else if (token == "PONDERING" || token == "PONDER") {
        if (!readInteger(in, val))
            return reject();
        options.pondering = val == 1;
    }
    // Protocol-required no-ops: these Gomocup/Yixin-Board options are accepted
    // but deliberately ignored.
    else if (token == "GAME_TYPE" || token == "THREAD_SPLIT_DEPTH"
             || token == "CHECKMATE" || token == "NBESTSYM") {
        if (!readInteger(in, val))
            return reject();
    }
    else if (token == "FOLDER") {
        // The rest of the line is the persistent folder path, deliberately ignored.
    }
    else if (token == "USEDATABASE") {
        if (!readInteger(in, val))
            return reject();
        if (val != 1)
            Search::Engine.setupDatabase(nullptr);
        else if (!Search::Engine.dbStorage()) {
            if (auto storage = Database::createDBStorage(Database::DatabaseCfg))
                Search::Engine.setupDatabase(std::move(storage));
        }
    }
    /////////////////////////////////////////////////
    // Other Extension
    /////////////////////////////////////////////////
    else if (token == "DATABASE_READONLY") {
        if (!readInteger(in, val))
            return reject();
        Database::DatabaseCfg.search.readonlyMode = val == 1;
    }
    else if (token == "SWAPABLE") {
        if (!readInteger(in, val))
            return reject();
        options.swapable = val == 1;
    }
    else if (token == "STRENGTH") {
        if (!readInteger(in, options.strengthLevel))
            return reject();
    }
    else if (token == "MAX_MOVES") {
        if (!readInteger(in, val, INT64_MIN, INT32_MAX))
            return reject();
        if (val <= 0)
            val = INT32_MAX;

        if (val != options.maxMoves) {
            options.maxMoves = val;

            // We need to clear TT in case of mistaken results stored
            Search::Engine.clear(true);
        }
    }
    else if (token == "DRAW_RESULT") {
        if (!readInteger(in, val))
            return reject();

        auto prevDrawResult = options.drawResult;

        switch (val) {
        default: MESSAGEL("Unknown draw_result, setting to 0."); [[fallthrough]];
        case 0: options.drawResult = Search::SearchOptions::RES_DRAW; break;
        case 1: options.drawResult = Search::SearchOptions::RES_BLACK_WIN; break;
        case 2: options.drawResult = Search::SearchOptions::RES_WHITE_WIN; break;
        }

        if (prevDrawResult != options.drawResult) {
            // We need to clear TT in case of mistaken results stored
            Search::Engine.clear(true);
        }
    }
    else if (token == "EVALUATOR_DRAW_BLACK_WINRATE") {
        float winRate;
        if (!(in >> winRate) || !atLineEnd(in))
            return reject();
        Evaluation::EvalCfg.drawBlackWinRate = std::clamp(winRate, 0.0f, 1.0f);
    }
    else if (token == "EVALUATOR_DRAW_RATIO") {
        float drawRatio;
        if (!(in >> drawRatio) || !atLineEnd(in))
            return reject();
        Evaluation::EvalCfg.drawRatio = std::clamp(drawRatio, 0.0f, 1.0f);
    }
    else if (token == "SEARCH_TYPE") {
        // createSearcher() would replace the searcher by alphabeta for an unknown name.
        if (!(in >> str) || !atLineEnd(in) || (upperInplace(str) != "ALPHABETA" && str != "MCTS"))
            return reject();
        const bool replan = options.maxMemoryBytes && Search::SearchCfg.budgetedPolicyCache;
        Search::Engine.setupSearcher(Search::createSearcher(str), !replan);
        if (replan)
            setSearcherMemoryLimit(options, board ? board->size() : 15);
        Search::Engine.clear(true);
    }
    else {
        MESSAGEL("Unknown Info Parameter: " << token);
    }
}

void clearHash()
{
    Search::Engine.clear(true);
    MESSAGEL("Transposition table cleared.");
}

void showHashUsage()
{
    int hashfull_permill = Search::TT.hashUsage();
    MESSAGEL("Transposition table full: " << hashfull_permill / 10 << "." << hashfull_permill % 10
                                          << "%");
}

void dumpHash()
{
    auto          path = readPathFromInput();
    std::ofstream hashout(path, std::ios_base::binary);
    if (hashout.is_open()) {
        Search::TT.dump(hashout);
        MESSAGEL("Transposition table dumped: " << pathToConsoleString(path));
    }
    else
        MESSAGEL("Failed to open file: " << pathToConsoleString(path));
}

void loadHash()
{
    auto          path = readPathFromInput();
    std::ifstream hashin(path, std::ios_base::binary);
    if (hashin.is_open() && Search::TT.load(hashin))
        MESSAGEL("Transposition table loaded successfully from " << pathToConsoleString(path));
    else
        MESSAGEL("Transposition table loaded failed, "
                 "please check if the file is correct.");
}

void reloadConfig(std::istream &in)
{
    configPath          = readPathFromInput(in);
    allowInternalConfig = configPath.empty();
    if (allowInternalConfig)
        MESSAGEL("No external config specified, reload internal config.");

    if (!loadConfig(true, &options, board ? board->size() : 15))
        ERRORL("Failed to load config. Please check if config file is correct.");
}

/// Builds the context for the database protocol handlers in dbcommand.cpp.
Command::DBCommandContext dbCommandContext(std::istream &in = std::cin)
{
    return {in, board.get(), options, Search::Engine.dbStorage()};
}

void setDatabase()
{
    auto databasePath = readPathFromInput();
    if (!databasePath.empty() && !Database::DatabaseCfg.type.empty()) {
        auto url = databasePath.u8string();
        if (auto newDatabaseStorage = Database::createDBStorage(Database::DatabaseCfg, url)) {
            Search::Engine.setupDatabase(std::move(newDatabaseStorage));
            Database::DatabaseCfg.url = std::move(url);
        }
    }
}

void restart(bool clearMemory)
{
    options.increment = options.gameBalance = freshBalance = 0;
    board->newGame(options.rule);
    Search::Engine.clear(clearMemory);
    std::cout << "OK" << std::endl;
}

void start(std::istream &in)
{
    int boardSize;
    if (!readInteger(in, boardSize, 5, MAX_BOARD_SIZE)) {
        ERRORL("Unsupported board size!");
        return;
    }

    // The position key does not contain the board size, so entries of another size are wrong here.
    const bool sizeChanged = board && boardSize != board->size();
    if (!board || sizeChanged) {
        auto candidateRange = candRange.value_or(Config::GeneralCfg.defaultCandidateRange);
        board               = std::make_unique<Board>(boardSize, candidateRange);
    }

    if (options.maxMemoryBytes && Search::SearchCfg.budgetedPolicyCache)
        setSearcherMemoryLimit(options, boardSize);
    restart(sizeChanged);
}

void rectStart()
{
    ERRORL("Rectangular board is not supported.");
}

void takeBack(std::istream &in)
{
    // The coordinate names an occupied cell or a pass, so only its syntax is checked.
    int x, y;
    if (!readCoord(in, x, y) || !atLineEnd(in))
        ERRORL("Coord is not valid.");
    else if (board->ply() > 0) {
        board->undo(options.rule);
        std::cout << "OK" << std::endl;
    }
    else
        ERRORL("Board is empty now.");
}

void begin(Time received)
{
    // The YXANALZ root-move whitelist is one-shot: drop any list left by a prior
    // YXANALZ turn so it cannot leak into this search.
    options.rootMovesWhitelist.clear();

    if (board->ply() != 0)
        ERRORL("Board is not empty.");
    else
        think(*board, received);
}

void turn(std::istream &in, Time received)
{
    auto pos = parseLegalCoord(in, *board);
    if (!pos.has_value())
        return;
    if (!atLineEnd(in)) {
        ERRORL("Unexpected input after the coord.");
        return;
    }

    // One-shot YXANALZ whitelist: clear before this normal turn search.
    options.rootMovesWhitelist.clear();
    options.multiPV     = 1;
    options.balanceMode = Search::SearchOptions::BALANCE_NONE;
    board->move(options.rule, *pos);
    think(*board, received);
}

void getPosition(std::optional<Time> received)
{
    board->newGame(options.rule);
    // One-shot YXANALZ whitelist: clear before rebuilding the position.
    options.rootMovesWhitelist.clear();
    options.multiPV     = 1;
    options.balanceMode = Search::SearchOptions::BALANCE_NONE;

    // Read position sequence
    enum SideFlag { SELF = 1, OPPO = 2, WALL = 3 };
    std::vector<std::pair<Pos, SideFlag>> position;

    while (true) {
        std::string coordStr;
        std::cin >> coordStr;
        upperInplace(coordStr);

        if (coordStr == "DONE" || !std::cin.good())
            break;

        std::optional<Pos> pos;
        int                color = -1;
        {
            std::stringstream ss;
            char              comma;
            ss << coordStr;
            pos = parseLegalCoord(ss, *board);
            ss >> comma >> color;
        }

        if (pos.has_value()) {
            if (color == SELF || color == OPPO || color == WALL && *pos != Pos::NONE)
                position.emplace_back(*pos, static_cast<SideFlag>(color));
            else
                ERRORL("Color is not a valid value, must be one of [1, 2, 3].");
        }
    }

    // The first move (either real move or pass) is always considered as BLACK
    Color selfColor = BLACK;
    for (auto [pos, side] : position) {
        if (side != WALL) {
            selfColor = side == SELF ? BLACK : WHITE;
            break;
        }
    }

    // Put stones on board
    for (auto [pos, side] : position) {
        if (side == WALL)  // Currently wall is not supported
            continue;

        // Cap the total number of moves: one entry may add an extra pass plus
        // the move itself, and the per-ply board state arrays hold at most
        // cellCount()*2 moves.
        if (board->ply() + 2 > board->cellCount() * 2) {
            ERRORL("Too many moves in the position.");
            return;
        }

        // Make sure current side to move correspond to the input side
        // If not, we add an extra PASS move to flip the side
        if (side == SELF && board->sideToMove() != selfColor
            || side == OPPO && board->sideToMove() != ~selfColor) {
            if (checkLastMoveIsNotPass(*board))
                return;

            board->move(options.rule, Pos::PASS);
        }

        if (pos == Pos::PASS && checkLastMoveIsNotPass(*board))
            return;

        // The read loop validated coordinates against an empty board, so
        // duplicated coordinates can only be rejected here, against the
        // actual position built so far.
        if (!board->isLegal(pos)) {
            ERRORL("Coord is not valid or empty.");
            return;
        }

        board->move(options.rule, pos);
    }

    // Start thinking if needed
    if (received)
        think(*board, received);
}

void getBlock(bool remove = false)
{
    int               x, y;
    std::string       coordStr;
    std::stringstream ss;

    while (true) {
        std::cin >> coordStr;
        upperInplace(coordStr);

        if (coordStr == "DONE" || !std::cin.good())
            break;

        // Reset the stream to hold only this token, so that a previous bad
        // token can not break the parse of the following coordinates
        ss.str(coordStr);
        ss.clear();
        if (!readCoord(ss, x, y)) {
            ERRORL("Block coord is a pass or invalid.");
            continue;
        }

        Pos pos = inputCoordConvert(x, y, board->size(), Config::GeneralCfg.ioCoordMode);
        if (!board->isInBoard(pos) || pos == Pos::PASS) {
            ERRORL("Block coord is a pass or invalid.");
            continue;
        }

        auto &blockMoves = options.blockMoves;
        if (remove) {
            blockMoves.erase(std::remove(blockMoves.begin(), blockMoves.end(), pos),
                             blockMoves.end());
        }
        else if (std::find(blockMoves.begin(), blockMoves.end(), pos) == blockMoves.end()) {
            blockMoves.push_back(pos);
        }
    }
}

void nbest(std::istream &in)
{
    uint16_t multiPV;
    if (!readInteger(in, multiPV)) {
        ERRORL("YXNBEST count must be 0..65535.");
        return;
    }

    // One-shot YXANALZ whitelist: YXNBEST generates its own root list.
    options.rootMovesWhitelist.clear();
    think(*board, std::nullopt, std::max<uint16_t>(multiPV, 1));
}

/// YXANALZ handler: analyze an explicit user-supplied allow-list of depth-0 root
/// moves for the side to move on the current board, instead of the engine-generated
/// candidate list. Reads "x,y" tokens until DONE / EOF, validates each with
/// parseLegalCoord (in-board + empty), then additionally rejects PASS, Renju
/// forbidden points for black, and de-duplicates. If no move is valid, warns and
/// does not search. Otherwise forces
/// balanceMode = BALANCE_NONE, sets multiPV to the whitelist size and calls think(),
/// which searches every listed move as its own PV line (reused printPvCompletes path).
void analyzeMoves()
{
    // Rebuild the whitelist from scratch every time.
    options.rootMovesWhitelist.clear();
    std::vector<Pos> whitelist;

    while (true) {
        std::string coordStr;
        std::cin >> coordStr;
        if (!std::cin.good())
            break;
        upperInplace(coordStr);
        if (coordStr == "DONE")
            break;

        std::stringstream ss;
        ss << coordStr;
        // parseLegalCoord prints its own error for an out-of-board / occupied /
        // forbidden-point coord and returns nullopt -> just skip that entry.
        std::optional<Pos> pos = parseLegalCoord(ss, *board);
        if (!pos.has_value())
            continue;
        if (*pos == Pos::PASS) {
            ERRORL("Analyze move can not be a pass, ignored.");
            continue;
        }
        // parseLegalCoord only checks in-board + emptiness, not the Renju
        // forbidden-point rule. A forbidden point is not a legal move for black,
        // so drop it here rather than feeding an illegal root move to the search.
        if (options.rule.rule == RENJU && board->sideToMove() == BLACK
            && board->checkForbiddenPoint(*pos)) {
            ERRORL("Analyze move is a forbidden point, ignored.");
            continue;
        }
        if (std::count(whitelist.begin(), whitelist.end(), *pos))
            continue;  // silently de-duplicate

        whitelist.push_back(*pos);
    }

    if (whitelist.empty()) {
        ERRORL("No valid analyze move");
        return;
    }

    options.rootMovesWhitelist = std::move(whitelist);
    options.balanceMode        = Search::SearchOptions::BALANCE_NONE;
    options.multiPV = std::max<uint16_t>(1, (uint16_t)options.rootMovesWhitelist.size());
    think(*board, std::nullopt, options.multiPV);
}

/// YXVCN handler: run one search in VCN mode at level 2..4 (the side to move is the attacker),
/// then restore the level set by INFO VCTHREAD. The level is copied into the search context when
/// thinking starts, so restoring it right after think() returns is safe.
void searchVCN(std::istream &in)
{
    int level;
    if (!readInteger(in, level, 2, 4)) {
        ERRORL("YXVCN level must be 2..4.");
        return;
    }
    options.rootMovesWhitelist.clear();
    options.multiPV = 1;

    const Search::VCNLevel prevLevel = options.vcnMode.n;
    options.vcnMode.n                = static_cast<Search::VCNLevel>(level - 1);
    think(*board, std::nullopt);
    options.vcnMode.n = prevLevel;
}

void showForbid()
{
    std::cout << "FORBID ";
    if (board->sideToMove() == BLACK) {
        FOR_EVERY_EMPTY_POS(board, pos)
        {
            if (board->checkForbiddenPoint(pos)) {
                auto [cx, cy] = outputCoordConvert(pos, board->size(), Config::GeneralCfg.ioCoordMode);
                std::cout << std::setfill('0') << std::setw(2) << cx << std::setfill('0')
                          << std::setw(2) << cy;
            }
        }
    }
    std::cout << '.' << std::endl;
}

void balance(std::istream &in, Search::SearchOptions::BalanceMode mode)
{
    int bias;
    if (!readInteger(in, bias, VALUE_EVAL_MIN, VALUE_EVAL_MAX)) {
        ERRORL("Balance target must be an integer between " << VALUE_EVAL_MIN << " and "
                                                            << VALUE_EVAL_MAX << '.');
        return;
    }

    // One-shot YXANALZ whitelist: clear before a balance search.
    options.rootMovesWhitelist.clear();

    // Revert bias for balance two mode
    options.balanceBias = mode == Search::SearchOptions::BALANCE_TWO ? -bias : bias;

    if (board->ply() == 0)
        Opening::expandCandidateHalfBoard(*board);

    think(*board, std::nullopt, 1, mode, false, true);
}

void searchDefend()
{
    // One-shot YXANALZ whitelist: YXSEARCHDEFEND generates its own root list.
    options.rootMovesWhitelist.clear();
    options.multiPV = board->movesLeft();
    think(*board, std::nullopt, std::max<uint16_t>(options.multiPV, 1));
}

void swap2board()
{
    // One-shot YXANALZ whitelist: clear before a swap2 search (getPosition() also
    // clears it, but keep this explicit alongside the other think entry points).
    options.rootMovesWhitelist.clear();
    if (options.rule.opRule != GameRule::SWAP2)
        options.increment = options.gameBalance = freshBalance = 0;
    options.rule.opRule = GameRule::SWAP2;
    getPosition(std::nullopt);

    // For empty board, we manually put some openings
    if (board->ply() == 0) {
        Pos        opening[3];
        ActionType action;
        if (Opening::probeOpening(*board, options.rule, action, opening[0])) {
            opening[0] = board->getRecentMove(2);
            opening[1] = board->getRecentMove(1);
            opening[2] = board->getRecentMove(0);
        }
        else {
            MESSAGEL("No available opening is in database!");
            opening[0] = Pos(0, 0);
            opening[1] = Pos(2, 1);
            opening[2] = Pos(2, 4);
        }

        std::cout << CoordText {opening[0], board->size(), Config::GeneralCfg.ioCoordMode} << ' '
                  << CoordText {opening[1], board->size(), Config::GeneralCfg.ioCoordMode} << ' '
                  << CoordText {opening[2], board->size(), Config::GeneralCfg.ioCoordMode} << std::endl;
    }
    else {
        think(*board, std::nullopt, 1, Search::SearchOptions::BALANCE_NONE, true);
    }
}

void traceBoard()
{
    Board      &position   = Search::Engine.prepareTraceBoard(*board, options);
    std::string traceInfo  = position.trace(options.rule);
    auto        traceLines = split(traceInfo, "\n");
    for (const auto &line : traceLines) {
        MESSAGEL(line);
    }
}

void traceSearch()
{
    Board &board = Search::Engine.prepareTraceBoard(*GomocupProtocol::board, options);

    // Legal moves
    Search::MovePicker movePicker(options.rule,
                                  board,
                                  Search::MovePicker::ExtraArgs<Search::MovePicker::ROOT> {});
    std::vector<Pos>   moveList;
    while (Pos move = movePicker())
        moveList.push_back(move);
    MESSAGEL("Legal Moves[" << moveList.size() << "]: " << MovesText {moveList});

    Opening::filterSymmetryMoves(board, moveList);
    MESSAGEL("Root Moves(exclude symmetry)[" << moveList.size() << "]: " << MovesText {moveList});

    // Static evaluation (black point of view)
    Value eval    = Evaluation::evaluate(board, options.rule);
    Value evalPOB = board.sideToMove() == BLACK ? eval : -eval;
    MESSAGEL("Static Eval[Black]: " << evalPOB << " (WDL " << std::fixed << std::setprecision(2)
                                    << (Evaluation::valueToWinRate(evalPOB) * 100.0f) << ", SF "
                                    << std::setprecision(2) << Evaluation::ScalingFactor << ")");

    if (board.evaluator()) {
        auto  v     = board.evaluator()->evaluateValue(board);
        Value value = board.sideToMove() == BLACK ? v.value() : -v.value();
        float win   = board.sideToMove() == BLACK ? v.win() : v.loss();
        float loss  = board.sideToMove() == BLACK ? v.loss() : v.win();
        MESSAGEL("Evaluator Eval[Black]: " << value << " WR: " << std::setprecision(4) << win
                                           << " LR: " << loss << " DR: " << v.draw());
    }

    // Hash entry
    Value ttValue;
    Value ttEval;
    bool  ttIsPv;
    Bound ttBound;
    Pos   ttMove;
    int   ttDepth;
    if (Search::TT
            .probe(board.zobristKey(), ttValue, ttEval, ttIsPv, ttBound, ttMove, ttDepth, 0)) {
        const char *BoundType[] = {"x", "<", ">", "="};

        MESSAGEL("TTEntry: " << (ttIsPv ? "(pv)" : ""));
        MESSAGEL("  depth: " << ttDepth);
        MESSAGEL("  value: (" << BoundType[ttBound] << ") " << ttValue);
        MESSAGEL("  eval: " << ttEval);
        MESSAGEL("  bestmove: " << ttMove);
    }
    else
        MESSAGEL("No TTEntry found.");
}

void exportModel(std::istream &in)
{
    auto          modelPath = readPathFromInput(in);
    std::ofstream modelFile(modelPath, std::ios::binary);
    if (!modelFile.is_open())
        ERRORL("Unable to open weight file: " << modelPath);
    else
        Config::exportModel(modelFile);
}

void loadModel(std::istream &in)
{
    auto modelPath = readPathFromInput(in);
    if (modelPath.empty())
        ERRORL("LOADMODEL needs a path.");
    else
        loadModelFromFile(modelPath);
}

/// True for the commands that take their arguments from std::cin instead of their own line:
/// - a block up to DONE, which may start on the command line. Yixin-Board sends no newline after
///   the quoted text of YXEDITTEXTDATABASE;
/// - a path. Yixin-Board sends it on the line after the command, other clients on the same line.
bool readsPastLine(const std::string &cmd)
{
    static const std::unordered_set<std::string> Commands {
        "BOARD",
        "YXBOARD",
        "SWAP2BOARD",
        "YXBLOCK",
        "YXBLOCKUNDO",
        "YXANALZ",
        "YXQUERYDATABASEALL",
        "YXQUERYDATABASEONE",
        "YXQUERYDATABASETEXT",
        "YXQUERYDATABASEALLT",
        "YXEDITTVDDATABASE",
        "YXEDITTEXTDATABASE",
        "YXEDITLABELDATABASE",
        "YXDELETEDATABASEONE",
        "YXDELETEDATABASEALL",
        "YXDELETEDATABASEALLPASS",
        "YXHASHDUMP",
        "YXHASHLOAD",
        "YXSETDATABASE",
        "YXDBTOTXTALL",
        "YXDBTOTXT",
        "YXLIBTODB",
        "YXDBTOLIB",
        "YXDBSPLIT",
        "YXDBSPLITPASS",
    };
    return Commands.count(cmd) != 0;
}

/// Discards the rest of the current input line.
void dropLine()
{
    std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
}

/// Enter protocol loop once and fetch and execute one command from stdin.
/// @return True if program should exit now.
bool runProtocol()
{
    // Last guard: a handler that reads std::cin itself may leave it failed. Drop the line with the
    // bad token, otherwise every later read fails too.
    if (std::cin.fail() && !std::cin.eof() && !std::cin.bad()) {
        std::cin.clear();
        dropLine();
    }

    // Read the command from stdin in a blocking way
    std::string cmd;
    std::cin >> cmd;

    // Stop the protocol loop when reaching EOF or when the stream is broken
    // We do not stop thinking here, but let the outer loop to wait for its finish.
    if (!std::cin.good())
        return true;

    // We assume the command is in uppercase, but also support lowercase
    upperInplace(cmd);

    // Timestamp the command token, before waiting for arguments, BOARD rows
    // (including DONE), or the previous move's callback to release the lock.
    const Time received = cmd == "BEGIN" || cmd == "TURN" || cmd == "BOARD" ? now() : 0;

    auto CheckBoardOK = [&](auto f) {
        if (!board)
            ERRORL("No game has been started.");
        else
            f();
    };

    // For the commands in readsPastLine(): without a board, their input is consumed the way the
    // handler would, so that no part of it runs as a command.
    auto CheckBoardOrSkip = [&](auto f, auto skipInput) {
        CheckBoardOK(f);
        if (!board)
            skipInput();
    };
    auto SkipBlock = [] { skipPosition(std::cin); };
    auto SkipPath  = [] { readPathFromInput(); };
    auto SkipText  = [] {
        std::string text;
        std::cin >> std::ws >> std::quoted(text);
        skipPosition(std::cin);
    };
    auto SkipLabel = [] {
        dropLine();  // the label may itself be DONE
        skipPosition(std::cin);
    };

    // clang-format off
    if (cmd == "END")                          return Search::Engine.stopThinking(), true;
    else if (cmd == "STOP" || cmd == "YXSTOP") {
        // Raw stop first for minimal latency mid-search. A stop that races the
        // finish callback loses: the callback's nested ponder startThinking
        // resets the terminate flag after us. Acquiring protocolMutex
        // serializes behind any in-flight callback, so the second stop lands
        // on a just-started ponder; when nothing is running it is a no-op
        // cleared by the next startThinking.
        Search::Engine.stopThinking();
#ifdef MULTI_THREADING
        {
            std::lock_guard<std::mutex> stopLock(protocolMutex);
            Search::Engine.stopThinking();
        }
#endif
        dropLine();
        return false;
    }
    // Any other command is dropped while thinking; discard the rest of its
    // line as well, so its argument tokens are not parsed as commands later.
    else if (thinking)
        return dropLine(), false;

    // Any other command owns the rest of its line, so an argument can neither come from the next
    // line nor run as a command. Read it before taking the lock, because the read can block.
    std::istringstream line;
    if (!readsPastLine(cmd)) {
        std::string arguments;
        std::getline(std::cin, arguments);
        if (!arguments.empty() && arguments.back() == '\r')
            arguments.pop_back();
        line.str(arguments);
    }

#ifdef MULTI_THREADING
    std::lock_guard<std::mutex> lock(protocolMutex);
#endif

    // Stop pondering first for commands that may modify the board state
    if (cmd != "TURN"
     && cmd != "YXSHOWFORBID"
     && cmd != "YXBLOCKRESET"
     && cmd != "YXQUERYDATABASEALL"
     && cmd != "YXQUERYDATABASEONE"
     && cmd != "YXQUERYDATABASETEXT"
     && cmd != "YXQUERYDATABASEALLT")      Search::Engine.stopThinking();

    if (cmd == "ABOUT")                    std::cout << getEngineInfo() << std::endl;
    else if (cmd == "START")               start(line);
    else if (cmd == "RECTSTART")           rectStart();
    else if (cmd == "INFO")                getOption(line);
    else if (cmd == "YXSHOWINFO")          setGUIMode();
    else if (cmd == "YXHASHCLEAR")         clearHash();
    else if (cmd == "YXSHOWHASHUSAGE")     showHashUsage();
    else if (cmd == "YXHASHDUMP")          dumpHash();
    else if (cmd == "YXHASHLOAD")          loadHash();
    else if (cmd == "YXSETDATABASE")       setDatabase();
    else if (cmd == "YXSAVEDATABASE")      { auto ctx = dbCommandContext(); saveDatabase(ctx); }
    else if (cmd == "YXDBTOTXTALL")        { auto ctx = dbCommandContext(); databaseToTxt(ctx, false); }
    else if (cmd == "YXDBTOTXT")           { auto ctx = dbCommandContext(); databaseToTxt(ctx, true); }
    else if (cmd == "YXLIBTODB")           { auto ctx = dbCommandContext(); libToDatabase(ctx); }
    else if (cmd == "YXDBTOLIB")           CheckBoardOrSkip([] { auto ctx = dbCommandContext(); databaseToLib(ctx); }, SkipPath);
    else if (cmd == "RELOADCONFIG")        reloadConfig(line);
    else if (cmd == "LOADMODEL")           loadModel(line);
    else if (cmd == "EXPORTMODEL")         exportModel(line);
    else if (cmd == "BENCH")               benchmark(&options);
#ifdef AB_TUNING
    else if (cmd == "YXTUNING")            std::cout << Search::AB::describeTuning(Search::SearchCfg) << "TUNING END" << std::endl;
#endif
    else if (cmd == "RESTART")             CheckBoardOK([] { restart(false); });
    else if (cmd == "TAKEBACK")            CheckBoardOK([&] { takeBack(line); });
    else if (cmd == "BEGIN")               CheckBoardOK([&] { begin(received); });
    else if (cmd == "TURN")                CheckBoardOK([&] { turn(line, received); });
    else if (cmd == "BOARD")               CheckBoardOrSkip([&] { getPosition(received); }, SkipBlock);
    else if (cmd == "YXBOARD")             CheckBoardOrSkip([] { getPosition(std::nullopt); }, SkipBlock);
    else if (cmd == "YXBLOCK")             CheckBoardOrSkip([] { getBlock(false); }, SkipBlock);
    else if (cmd == "YXBLOCKUNDO")         CheckBoardOrSkip([] { getBlock(true); }, SkipBlock);
    else if (cmd == "YXBLOCKRESET")        CheckBoardOK([] { options.blockMoves.clear(); });
    else if (cmd == "YXNBEST")             CheckBoardOK([&] { nbest(line); });
    else if (cmd == "YXANALZ")             CheckBoardOrSkip(analyzeMoves, SkipBlock);
    else if (cmd == "YXVCN")               CheckBoardOK([&] { searchVCN(line); });
    else if (cmd == "YXSHOWFORBID")        CheckBoardOK(showForbid);
    else if (cmd == "YXBALANCEONE")        CheckBoardOK([&] { balance(line, Search::SearchOptions::BALANCE_ONE); });
    else if (cmd == "YXBALANCETWO")        CheckBoardOK([&] { balance(line, Search::SearchOptions::BALANCE_TWO); });
    else if (cmd == "YXQUERYDATABASEALL")  CheckBoardOrSkip([] { auto ctx = dbCommandContext(); queryDatabaseAll(ctx, true); }, SkipBlock);
    else if (cmd == "YXQUERYDATABASEONE")  CheckBoardOrSkip([] { auto ctx = dbCommandContext(); queryDatabaseOne(ctx, true); }, SkipBlock);
    else if (cmd == "YXQUERYDATABASETEXT") CheckBoardOrSkip([] { auto ctx = dbCommandContext(); queryDatabaseText(ctx, true); }, SkipBlock);
    else if (cmd == "YXQUERYDATABASEALLT") CheckBoardOrSkip([] { auto ctx = dbCommandContext(); queryDatabaseAll(ctx, true); queryDatabaseText(ctx, false); }, SkipBlock);
    else if (cmd == "YXEDITTVDDATABASE")   CheckBoardOrSkip([] { auto ctx = dbCommandContext(); editDatabaseTVD(ctx); }, SkipBlock);
    else if (cmd == "YXEDITTEXTDATABASE")  CheckBoardOrSkip([] { auto ctx = dbCommandContext(); editDatabaseText(ctx); }, SkipText);
    else if (cmd == "YXEDITLABELDATABASE") CheckBoardOrSkip([] { auto ctx = dbCommandContext(); editDatabaseBoardLabel(ctx); }, SkipLabel);
    else if (cmd == "YXDELETEDATABASEONE") CheckBoardOrSkip([] { auto ctx = dbCommandContext(); deleteDatabaseOne(ctx, true); }, SkipBlock);
    else if (cmd == "YXDELETEDATABASEALL") CheckBoardOrSkip([] { auto ctx = dbCommandContext(); deleteDatabaseAll(ctx, true); }, SkipBlock);
    else if (cmd == "YXDELETEDATABASEALLPASS") CheckBoardOrSkip([] { auto ctx = dbCommandContext(); deleteDatabaseAll(ctx, true, Database::BranchScope::IncludePass); }, SkipBlock);
    else if (cmd == "YXSEARCHDEFEND")      CheckBoardOK(searchDefend);
    else if (cmd == "YXDBSPLIT")           CheckBoardOrSkip([] { auto ctx = dbCommandContext(); splitDatabase(ctx); }, SkipPath);
    else if (cmd == "YXDBSPLITPASS")       CheckBoardOrSkip([] { auto ctx = dbCommandContext(); splitDatabase(ctx, Database::BranchScope::IncludePass); }, SkipPath);
    else if (cmd == "YXDBMERGE")           CheckBoardOK([&] { auto ctx = dbCommandContext(line); mergeDatabase(ctx); });
    else if (cmd == "SWAP2BOARD")          CheckBoardOrSkip(swap2board, SkipBlock);
    else if (cmd == "TRACEBOARD")          CheckBoardOK(traceBoard);
    else if (cmd == "TRACESEARCH")         CheckBoardOK(traceSearch);
    else if (!GUIMode)                     ERRORL("Unknown command: " << cmd);
    // clang-format on

    return false;
}

}  // namespace Command::GomocupProtocol

#ifdef __EMSCRIPTEN__
    #include <emscripten.h>

    #ifdef MULTI_THREADING
        #include <emscripten/atomic.h>
static uint32_t loop_ready = 0;  // count variable for atomic wait
    #endif

/// Entry point of one gomocup protocol iter for WASM build
extern "C" void gomocupLoopOnce()
{
    #ifdef MULTI_THREADING
    emscripten_atomic_add_u32(&loop_ready, 1);
    emscripten_atomic_notify(&loop_ready, 1);
    #else
    if (Command::GomocupProtocol::runProtocol())
        emscripten_force_exit(EXIT_SUCCESS);
    #endif
}
#endif

/// Wrap around runProtocol(), looping until exit condition is met.
/// This will only return after all searching threads have ended.
void Command::gomocupLoop()
{
    // Init tuning parameter table
    Tuning::TuneMap::init();

    for (;;) {
#ifdef __EMSCRIPTEN__
    #ifdef MULTI_THREADING
        while (emscripten_atomic_load_u32(&loop_ready) == 0)
            emscripten_atomic_wait_u32(&loop_ready, 0, -1);
        emscripten_atomic_sub_u32(&loop_ready, 1);
    #else
        // We do not run infinite loop in single thread build, instead we manually
        // call gomocupLoopOnce() for each command to avoid hanging the main thread.
        return;
    #endif
#endif

        // Run the protocol loop for one iter
        if (GomocupProtocol::runProtocol())
            break;

#ifdef MULTI_THREADING
        // For multi-threading build, yield before reading the next
        // command to avoid possible busy waiting. Most of time reading
        // from std::cin would block so this may not necessary.
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
    }

    // Forbid the search-finish callback from starting a new ponder search, and
    // stop a running one (a ponder search never stops by itself), otherwise the
    // wait below would never return. A normal search is left to finish so that
    // its best move is still printed.
    {
#ifdef MULTI_THREADING
        std::lock_guard<std::mutex> lock(protocolMutex);
#endif
        GomocupProtocol::exiting = true;
        if (Search::Engine.ctx.inPonder)
            Search::Engine.stopThinking();
    }

    // If there is any thread still running, wait until they exited.
    Search::Engine.waitForIdle();
    Search::Engine.setNumThreads(0);

#ifdef __EMSCRIPTEN__
    emscripten_force_exit(EXIT_SUCCESS);
#endif
}
