// SEARCH-22 (2026-12-28). Compares three versions of quickWinCheck and settles every five-ply claim
// that any of them makes with the independent oracle in tests/mate5.h. Built by build.sh.
//
//   compare check FILE...
//       Listed positions.
//   compare games GAMES
//       Seeded games on every rule and board size.
//   compare mutate COUNT FILE...
//       Mutations of the listed positions that reach a changed path, COUNT positions per path.
//   compare search DRIVER NODES RANGE FILE
//       Engine searches that follow one version (base, narrow or fallback), candidates s3 or full.
//
// Run it in a directory with config.toml and the weights, or in an empty one for the built-in
// evaluator. Environment: JOBS is the number of oracle threads (default 6), MEMORY_MB the search
// memory (default 16, MCTS needs more), VCN the level of an attack search by the side to move (2 to
// 4, default off), NBEST the number of best moves as in YXNBEST, DEPTH a depth limit with the search
// settings of BENCH. NODES may then be 0.
//
// A position is "rule size x,y x,y pass ...", rule 0 Freestyle, 1 Standard, 2 Renju. The upper-case
// PASS in the review's files only marks a line. Claims that are not shared by all versions, or not
// proven, go to claims.txt. "vcf" marks calls that ask for wins by fours only. A search also writes
// results.txt, one line per position: rule, index, nodes, claims that fallback adds to base and
// claims that it drops (calls), value and PV. changed.py compares two of these files.

#include "command/command.h"
#include "config.h"
#include "game/wincheck.h"
#include "search/searchconfig.h"
#include "search/searchengine.h"
#include "search/searchthread.h"
#include "tests/mate5.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>

namespace {

constexpr const char *RuleNames[] = {"freestyle", "standard", "renju"};

struct Position
{
    Rule             rule;
    int              size;
    std::vector<Pos> moves;
    bool             vcfOnly = false;
    int              claims  = 0;  // one bit per version that reports a mate in five
    size_t           calls   = 1;
};

/// What the oracle says about a claim.
enum Truth {
    PROVEN,      // an attack without a legal counter-four wins against every reply
    OTHER_LINE,  // the position is won within five plies, but by no such attack
    NO_WIN,
};

struct Verdict
{
    Truth truth;
    int   attacks = 0;
    int   safe    = 0;      // attacks without a legal counter-four, up to the first that wins
    bool  fake    = false;  // Renju: a four-three of Black failed because its four is a foul
    bool  broken  = false;  // any other attack without a counter-four failed
    bool  lost    = false;  // the fallback gave up a base or narrow claim whose own attack is safe
};

std::string text(const Position &p)
{
    std::string s = std::to_string(p.rule) + " " + std::to_string(p.size);
    for (Pos m : p.moves)
        s += m == Pos::PASS ? " pass" : " " + std::to_string(m.x()) + "," + std::to_string(m.y());
    return s;
}

std::vector<Position> load(int files, char *names[])
{
    std::vector<Position> result;
    for (int i = 0; i < files; i++) {
        std::ifstream in(names[i]);
        if (!in)
            throw std::runtime_error(std::string("cannot read ") + names[i]);
        for (std::string line; std::getline(in, line);) {
            std::istringstream words(line);
            int                rule, size;
            if (!(words >> rule >> size))
                continue;
            Position p {Rule(rule), size, {}};
            for (std::string word; words >> word;) {
                int x, y;
                if (word == "pass")
                    p.moves.push_back(Pos::PASS);
                else if (std::sscanf(word.c_str(), "%d,%d", &x, &y) == 2)
                    p.moves.emplace_back(x, y);
                else if (word != "PASS")
                    throw std::runtime_error("bad token " + word);
            }
            result.push_back(p);
        }
    }
    return result;
}

void replay(Board &board, const Position &p)
{
    board.newGame(p.rule);
    for (Pos m : p.moves)
        board.move<Board::MoveType::NO_EVAL>(p.rule, m);
}

int claimsOf(const WinChecks::Values &values, int ply)
{
    int bits = 0;
    for (size_t i = 0; i < values.size(); i++)
        bits |= (values[i] == mate_in(ply + 5)) << i;
    return bits;
}

/// The attacks behind the static claims: four-threes or double threes.
std::vector<Pos> attacks(const Board &board, Pattern4 kind)
{
    std::vector<Pos> result;
    FOR_EVERY_EMPTY_POS(&board, p)
    if (board.pattern4(p, board.sideToMove()) == kind)
        result.push_back(p);
    return result;
}

Verdict judge(const Position &p)
{
    Board board(p.size, CandidateRange::FULL_BOARD);
    replay(board, p);
    Mate5     oracle(p.rule, p.size, p.moves);
    const int fourThree =
        claimsOf(WinChecks::ask(p.rule, board, 0, VALUE_MATE_IN_MAX_PLY, true), 0);
    Verdict v {NO_WIN};
    for (Pattern4 kind : {C_BLOCK4_FLEX3, F_FLEX3_2X}) {
        if (kind == F_FLEX3_2X && p.vcfOnly)
            break;
        // A claim that already follows from a four-three says nothing about the double threes.
        const int claimedBy = kind == C_BLOCK4_FLEX3 ? fourThree : p.claims & ~fourThree;
        for (Pos attack : attacks(board, kind)) {
            v.attacks++;
            if (!oracle.counterFours(attack).empty())
                continue;
            v.safe++;
            v.lost |= (claimedBy & 3) && !(p.claims & 4);
            if (oracle.winsAfter(attack)) {
                v.truth = PROVEN;
                return v;
            }
            (p.rule == RENJU && board.sideToMove() == BLACK ? v.fake : v.broken) = true;
        }
    }
    if (oracle.wins())
        v.truth = OTHER_LINE;
    return v;
}

int unproven = 0, lost = 0, broken = 0;

void settle(const std::vector<Position> &positions, std::ofstream &out)
{
    std::vector<Verdict>     verdicts(positions.size());
    std::atomic<size_t>      next = 0;
    std::vector<std::thread> pool;
    const char              *jobs = std::getenv("JOBS");
    for (int i = 0; i < (jobs ? std::atoi(jobs) : 6); i++)
        pool.emplace_back([&] {
            for (size_t j; (j = next++) < positions.size();)
                verdicts[j] = judge(positions[j]);
        });
    for (auto &t : pool)
        t.join();

    struct Row
    {
        size_t positions, calls, truth[3], passes, fakes;
    };
    std::map<std::tuple<int, bool, int>, Row> table;
    for (size_t i = 0; i < positions.size(); i++) {
        const auto &p = positions[i];
        const auto &v = verdicts[i];
        auto       &r = table[{p.rule, p.vcfOnly, -p.claims}];
        r.positions++;
        r.calls += p.calls;
        r.truth[v.truth]++;
        r.passes += std::count(p.moves.begin(), p.moves.end(), Pos::PASS) > 0;
        r.fakes += v.fake;
        broken += v.broken;
        unproven += (p.claims & 4) && v.truth != PROVEN;
        lost += v.lost;
        if (p.claims != 7 || v.truth != PROVEN) {
            out << text(p) << " # " << (p.vcfOnly ? "vcf " : "") << "claims";
            for (int k = 0; k < 3; k++)
                if (p.claims >> k & 1)
                    out << ' ' << WinChecks::Names[k];
            out << (v.truth == PROVEN       ? ", proven"
                    : v.truth == OTHER_LINE ? ", other line"
                                            : ", no win")
                << ", safe " << v.safe << " of " << v.attacks << '\n';
        }
    }
    for (const auto &[key, r] : table) {
        const auto [rule, vcfOnly, bits] = key;
        std::printf(
            "%-9s %-3s %-4s %-6s %-8s distinct %7zu calls %8zu | proven %7zu other line %5zu "
            "no win %5zu | with a pass %6zu, with a fake four-three %zu\n",
            RuleNames[rule],
            vcfOnly ? "vcf" : "",
            -bits & 1 ? "base" : "-",
            -bits & 2 ? "narrow" : "-",
            -bits & 4 ? "fallback" : "-",
            r.positions,
            r.calls,
            r.truth[PROVEN],
            r.truth[OTHER_LINE],
            r.truth[NO_WIN],
            r.passes,
            r.fakes);
    }
    std::fflush(stdout);
}

// ---------------------------------------------------------------------------------------------

/// Claims of all versions. The candidate range must not matter.
int ask(const Position &p)
{
    int bits = -1;
    for (auto range = CandidateRange::SQUARE2; range <= CandidateRange::FULL_BOARD;
         range      = CandidateRange(int(range) + 1)) {
        Board board(p.size, range);
        replay(board, p);
        const int now =
            claimsOf(WinChecks::ask(p.rule, board, 0, VALUE_MATE_IN_MAX_PLY, p.vcfOnly), 0);
        if (bits >= 0 && now != bits)
            throw std::runtime_error("the candidate range changes a claim: " + text(p));
        bits = now;
    }
    return bits;
}

struct Recorder
{
    std::unordered_map<uint64_t, size_t> index;
    std::vector<Position>                positions;
    size_t                               calls, claims[3];
    size_t                               hidden;          // calls that need the fallback
    size_t                               added, dropped;  // in the current search

    void clear()
    {
        index.clear();
        positions.clear();
        calls = claims[0] = claims[1] = claims[2] = hidden = 0;
    }
} recorder;

void record(Rule rule, const Board &board, int ply, bool vcfOnly, const WinChecks::Values &values)
{
    const int bits = claimsOf(values, ply);
    recorder.calls++;
    // Only a hidden four stops White's double three. This leaves out the Renju beta gate.
    if (rule == RENJU && board.sideToMove() == WHITE && !vcfOnly && values[1] == VALUE_ZERO
        && board.p4Count(WHITE, F_FLEX3_2X) && !board.p4Count(BLACK, A_FIVE)
        && !fallback::mayHaveCounterFour(board, BLACK) && fallback::foulPointWithFour(board))
        recorder.hidden++;
    if (!bits)
        return;
    for (int i = 0; i < 3; i++)
        recorder.claims[i] += bits >> i & 1;
    recorder.added += (bits & 5) == 4;
    recorder.dropped += (bits & 5) == 1;
    // The engine hashes stones and side to move. Searches of one rule can mix board sizes.
    const auto key = board.zobristKey() ^ (uint64_t(board.size()) << 8)
                     ^ (vcfOnly ? 0x9e3779b97f4a7c15 : 0);
    auto [it, isNew] = recorder.index.try_emplace(key, recorder.positions.size());
    if (!isNew) {
        recorder.positions[it->second].calls++;
        return;
    }
    Position p {rule, board.size(), {}, vcfOnly, bits};
    for (int i = 0; i < board.ply(); i++)
        p.moves.push_back(board.getHistoryMove(i));
    recorder.positions.push_back(std::move(p));
}

void search(const std::vector<Position> &list,
            uint64_t                     nodes,
            CandidateRange               range,
            std::ofstream               &out)
{
    std::ofstream results("results.txt");
    const char   *depth = std::getenv("DEPTH");
    if (depth) {
        Search::SearchCfg.aspirationWindow              = true;
        Search::SearchCfg.numIterationAfterSingularRoot = 0;
        Search::SearchCfg.numIterationAfterMate         = 0;
    }
    for (Rule rule : {FREESTYLE, STANDARD, RENJU}) {
        const auto start = std::chrono::steady_clock::now();
        size_t     n = 0, total = 0;
        recorder.clear();
        WinChecks::record = record;
        for (const auto &p : list) {
            if (p.rule != rule)
                continue;
            Board board(p.size, range);
            board.newGame(rule);
            for (Pos m : p.moves)
                board.move(rule, m);
            Search::SearchOptions options;
            options.infoMode            = Search::SearchOptions::INFO_NONE;
            options.disableOpeningQuery = true;
            options.rule                = {rule, GameRule::FREEOPEN};
            options.maxNodes            = nodes;
            if (depth)
                options.maxDepth = std::atoi(depth);
            if (const char *moves = std::getenv("NBEST"))
                options.multiPV = std::atoi(moves);
            if (const char *level = std::getenv("VCN")) {
                options.vcnMode.n        = Search::VCNLevel(std::atoi(level) - 1);
                options.vcnMode.attacker = board.sideToMove();
            }
            recorder.added = recorder.dropped = 0;
            Search::Engine.clear(true);
            Search::Engine.startThinking(board, options, false);
            Search::Engine.waitForIdle();
            const auto &moves = Search::Engine.main()->rootMoves;
            results << int(rule) << ' ' << n++ << ' ' << Search::Engine.nodesSearched() << ' '
                    << recorder.added << ' ' << recorder.dropped;
            if (!moves.empty()) {
                results << ' ' << int(moves[0].value);
                for (Pos m : moves[0].pv)
                    results << ' '
                            << (m == Pos::PASS
                                    ? "pass"
                                    : std::to_string(m.x()) + "," + std::to_string(m.y()));
            }
            results << '\n';
            total += Search::Engine.nodesSearched();
        }
        WinChecks::record = nullptr;
        if (!n)
            continue;
        std::printf(
            "%-9s %zu positions, %zu nodes, %zu calls, five-ply claims base %zu narrow %zu "
            "fallback %zu, only a hidden four against a double three %zu, %.0fs\n",
            RuleNames[rule],
            n,
            total,
            recorder.calls,
            recorder.claims[0],
            recorder.claims[1],
            recorder.claims[2],
            recorder.hidden,
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        settle(recorder.positions, out);
    }
}

void games(int count, std::ofstream &out)
{
    for (Rule rule : {FREESTYLE, STANDARD, RENJU})
        for (int size : {5, 15, 20, 22}) {
            size_t                seen = 0;
            std::vector<Position> claimed;
            for (int g = 0; g < count; g++)
                playSeededGame(rule,
                               size,
                               uint64_t(size) << 32 | g,
                               [&](const Board &, const auto &moves) {
                                   seen++;
                                   for (bool vcfOnly : {false, true}) {
                                       Position p {rule, size, moves, vcfOnly};
                                       if ((p.claims = ask(p)))
                                           claimed.push_back(std::move(p));
                                   }
                               });
            std::printf("%-9s %d games on %dx%d, %zu positions, %zu with a claim\n",
                        RuleNames[rule],
                        count,
                        size,
                        size,
                        seen,
                        claimed.size());
            settle(claimed, out);
        }
}

// ---------------------------------------------------------------------------------------------

/// The path of quickWinCheck that SEARCH-22 changes, or none.
enum Path { NO_PATH, DOUBLE_FOUR_ONLY, FOUR_THREE_MASKED, DOUBLE_THREE_MASKED, PATH_NB };

constexpr const char *PathNames[] = {"",
                                     "four-three against a double four only",
                                     "four-three against a four behind a foul",
                                     "double three against a four behind a foul"};

Path pathOf(const Board &board, Rule rule)
{
    const Color self = board.sideToMove(), oppo = ~self;
    if (board.p4Count(self, A_FIVE) + board.p4Count(oppo, A_FIVE) + board.p4Count(self, B_FLEX4))
        return NO_PATH;
    if (board.p4Count(oppo, C_BLOCK4_FLEX3) + board.p4Count(oppo, D_BLOCK4_PLUS)
        + board.p4Count(oppo, E_BLOCK4))
        return NO_PATH;
    if (board.p4Count(oppo, B_FLEX4))
        return rule != RENJU && board.p4Count(self, C_BLOCK4_FLEX3) ? DOUBLE_FOUR_ONLY : NO_PATH;
    if (rule != RENJU || self != WHITE || !board.p4Count(BLACK, FORBID))
        return NO_PATH;
    bool masked = false;
    FOR_EVERY_EMPTY_POS(&board, p)
    for (int dir = 0; dir < 4; dir++)
        masked |= board.pattern4(p, BLACK) == FORBID && board.pattern(p, BLACK, dir) >= B4;
    if (!masked)
        return NO_PATH;
    return board.p4Count(WHITE, C_BLOCK4_FLEX3) ? FOUR_THREE_MASKED
           : board.p4Count(WHITE, F_FLEX3_2X)   ? DOUBLE_THREE_MASKED
                                                : NO_PATH;
}

class Mutator
{
public:
    explicit Mutator(uint64_t seed) : prng(seed) {}

    /// A changed copy of `p`, legal from the first move on, or nothing.
    bool mutate(Position &p)
    {
        std::vector<Pos> stones[2];
        for (size_t i = 0; i < p.moves.size(); i++)
            stones[i % 2].push_back(p.moves[i]);
        for (int i = 1 + below(3); i > 0; i--)
            edit(stones, p.size);
        if (below(4) == 0)
            transform(stones, p);
        if (p.rule != RENJU && below(8) == 0) {
            std::swap(stones[BLACK], stones[WHITE]);
            stones[BLACK].push_back(nearby(stones, p.size));
        }
        p.moves.clear();
        for (size_t i = 0; i < stones[BLACK].size() + stones[WHITE].size(); i++) {
            if (i / 2 >= stones[i % 2].size())
                return false;
            p.moves.push_back(stones[i % 2][i / 2]);
        }
        return legalOrder(p);
    }

    /// Tries a few orders of the same stones until every move is legal and none makes five.
    bool legalOrder(Position &p)
    {
        for (int tries = 0; tries < 4; tries++) {
            if (legal(p))
                return true;
            for (size_t i = p.moves.size(); i > 2; i--)
                std::swap(p.moves[i - 1], p.moves[2 * below(int(i + 1) / 2) + (i - 1) % 2]);
        }
        return false;
    }

    int below(int n) { return int(prng() % n); }

private:
    Pos nearby(const std::vector<Pos> (&stones)[2], int size)
    {
        for (int tries = 0; tries < 50; tries++) {
            const auto &s = stones[below(2)];
            if (s.empty())
                continue;
            const Pos p     = s[below(int(s.size()))];
            const int reach = below(6) ? 2 : size;
            const int x     = p.x() + below(2 * reach + 1) - reach,
                      y     = p.y() + below(2 * reach + 1) - reach;
            if (x >= 0 && y >= 0 && x < size && y < size)
                return {x, y};
        }
        return {0, 0};
    }

    void edit(std::vector<Pos> (&stones)[2], int size)
    {
        auto drop = [&](Color c) {
            stones[c].erase(stones[c].begin() + below(int(stones[c].size())));
        };
        auto add = [&](Color c) {
            stones[c].insert(stones[c].begin() + below(int(stones[c].size()) + 1),
                             nearby(stones, size));
        };
        const Color c = Color(below(2));
        if (stones[BLACK].size() < 3 || stones[WHITE].size() < 3)
            return;
        switch (below(3)) {
        case 0: add(BLACK), add(WHITE); break;
        case 1: drop(BLACK), drop(WHITE); break;
        default: drop(c), add(c); break;
        }
    }

    /// Another symmetry, board size and place, often against an edge.
    void transform(std::vector<Pos> (&stones)[2], Position &p)
    {
        constexpr int                    Sizes[]  = {15, 20, 22};
        const int                        symmetry = below(8), old = p.size;
        int                              x0 = 99, y0 = 99, x1 = 0, y1 = 0;
        std::vector<std::pair<int, int>> cells[2];
        for (Color c : {BLACK, WHITE})
            for (Pos s : stones[c]) {
                int x = s.x(), y = s.y();
                if (symmetry & 1)
                    x = old - 1 - x;
                if (symmetry & 2)
                    y = old - 1 - y;
                if (symmetry & 4)
                    std::swap(x, y);
                cells[c].emplace_back(x, y);
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x),
                y1 = std::max(y1, y);
            }
        p.size          = Sizes[below(3)];
        const int roomX = p.size - (x1 - x0 + 1), roomY = p.size - (y1 - y0 + 1);
        if (roomX < 0 || roomY < 0) {
            p.size = old;
            return;
        }
        auto      offset = [&](int room) { return below(3) ? below(room + 1) : below(2) * room; };
        const int dx = offset(roomX) - x0, dy = offset(roomY) - y0;
        for (Color c : {BLACK, WHITE})
            for (size_t i = 0; i < cells[c].size(); i++)
                stones[c][i] = Pos(cells[c][i].first + dx, cells[c][i].second + dy);
    }

    static bool legal(const Position &p)
    {
        Board board(p.size, CandidateRange::FULL_BOARD);
        board.newGame(p.rule);
        for (Pos m : p.moves) {
            const Color side = board.sideToMove();
            if (!board.isEmpty(m) || board.pattern4(m, side) == A_FIVE
                || p.rule == RENJU && side == BLACK && board.checkForbiddenPoint(m))
                return false;
            board.move<Board::MoveType::NO_EVAL>(p.rule, m);
        }
        return true;
    }

    PRNG prng;
};

/// Which attack of a position is safe or, if none is, what refutes the first one.
enum Outcome { FIRST_SAFE, LATER_SAFE, ORDINARY_FOUR, FOUR_BEHIND_FOUL, OUTCOME_NB };

constexpr const char *OutcomeNames[] = {"first attack safe",
                                        "only a later attack safe",
                                        "none safe, ordinary four after the first",
                                        "none safe, legal four behind a foul after the first"};

/// Judged by the independent stones. `realFoul` reports a safe attack that leaves a four behind a
/// foul which Black really may not play.
Outcome outcomeOf(const Position &p, Path path, bool &realFoul)
{
    Board board(p.size, CandidateRange::FULL_BOARD);
    replay(board, p);
    Mate5      oracle(p.rule, p.size, p.moves);
    const auto list  = attacks(board, path == DOUBLE_THREE_MASKED ? F_FLEX3_2X : C_BLOCK4_FLEX3);
    Outcome    first = FIRST_SAFE;
    for (Pos attack : list) {
        const auto fours = oracle.counterFours(attack);
        board.move<Board::MoveType::NO_EVAL>(p.rule, attack);
        const Color oppo = board.sideToMove();
        if (fours.empty())
            FOR_EVERY_EMPTY_POS(&board, q)
        for (int dir = 0; dir < 4; dir++)
            realFoul |= board.pattern4(q, oppo) == FORBID && board.pattern(q, oppo, dir) >= B4;
        else if (attack == list[0]) first =
            std::any_of(fours.begin(),
                        fours.end(),
                        [&](Pos q) { return board.pattern4(q, oppo) != FORBID; })
                ? ORDINARY_FOUR
                : FOUR_BEHIND_FOUL;
        board.undo<Board::MoveType::NO_EVAL>(p.rule);
        if (fours.empty())
            return attack == list[0] ? FIRST_SAFE : LATER_SAFE;
    }
    return first;
}

bool mutate(size_t count, const std::vector<Position> &seeds, std::ofstream &out)
{
    bool complete = true;
    for (Path path : {DOUBLE_FOUR_ONLY, FOUR_THREE_MASKED, DOUBLE_THREE_MASKED}) {
        // Parents are drawn evenly over the outcomes seen so far, so the rare ones stay
        // represented.
        std::vector<Position>                pools[OUTCOME_NB], asked;
        std::unordered_map<uint64_t, size_t> seen;
        size_t  outcomes[OUTCOME_NB] {}, sizes[23] {}, realFouls = 0, tries = 0, found = 0;
        Mutator mutator(path);

        auto accept = [&](Position p, bool isSeed) {
            Board board(p.size, CandidateRange::FULL_BOARD);
            replay(board, p);
            if (pathOf(board, p.rule) != path
                || !seen.try_emplace(board.zobristKey() ^ p.rule ^ uint64_t(p.size) << 8).second)
                return;
            bool          realFoul = false;
            const Outcome outcome  = outcomeOf(p, path, realFoul);
            if (p.moves.size() < 60)
                pools[outcome].push_back(p);
            if (isSeed)
                return;
            outcomes[outcome]++;
            sizes[p.size]++;
            realFouls += realFoul;
            for (bool vcfOnly : {true, false}) {
                p.vcfOnly = vcfOnly;
                p.claims  = ask(p);
                asked.push_back(p);
            }
            found++;
        };
        for (const auto &p : seeds)
            accept(p, true);
        for (; found < count && tries < 1000 * count; tries++) {
            const auto &pool = pools[mutator.below(OUTCOME_NB)];
            if (pool.empty())
                continue;
            // Keep returning to the first parents, or the pool drifts to one crowded family.
            const int range =
                int(mutator.below(4) ? pool.size() : std::min<size_t>(pool.size(), 20));
            Position p = pool[mutator.below(range)];
            if (mutator.mutate(p))
                accept(std::move(p), false);
        }
        if (found < count) {
            std::fprintf(stderr, "%s generated only %zu of %zu requested positions after %zu tries\n",
                         PathNames[path], found, count, tries);
            complete = false;
        }
        std::printf(
            "%s: %zu positions from %zu tries, on 15/20/22 %zu %zu %zu, safe although a real "
            "foul makes a four %zu\n",
            PathNames[path],
            found,
            tries,
            sizes[15],
            sizes[20],
            sizes[22],
            realFouls);
        for (int i = 0; i < OUTCOME_NB; i++)
            std::printf("  %-52s %zu\n", OutcomeNames[i], outcomes[i]);
        settle(asked, out);
    }
    return complete;
}

void check(const std::vector<Position> &list, std::ofstream &out)
{
    std::vector<Position> asked;
    for (Position p : list) {
        p.claims        = ask(p);
        const Verdict v = judge(p);
        if (list.size() <= 20)
            std::printf(
                "%-9s %2zu moves: base %d narrow %d fallback %d, %s, safe %d of %d attacks\n",
                RuleNames[p.rule],
                p.moves.size(),
                p.claims & 1,
                p.claims >> 1 & 1,
                p.claims >> 2,
                v.truth == PROVEN       ? "proven"
                : v.truth == OTHER_LINE ? "won by another line"
                                        : "no win",
                v.safe,
                v.attacks);
        asked.push_back(std::move(p));
    }
    settle(asked, out);
}

}  // namespace

int main(int argc, char *argv[])
{
    const std::string mode = argc > 1 ? argv[1] : "";
    if (argc < 3 || mode == "mutate" && argc < 4 || mode == "search" && argc != 6) {
        std::fprintf(stderr, "see the head of compare.cpp for the arguments\n");
        return 2;
    }
    Command::CommandLine::init(1, argv);
    if (!Command::loadConfig())
        return 1;
    Config::GeneralCfg.messageMode = MsgMode::NONE;

    std::ofstream out("claims.txt");
    bool          complete = true;
    if (mode == "check")
        check(load(argc - 2, argv + 2), out);
    else if (mode == "games")
        games(std::atoi(argv[2]), out);
    else if (mode == "mutate")
        complete = mutate(std::atoi(argv[2]), load(argc - 3, argv + 3), out);
    else if (mode == "search") {
        const auto name =
            std::find(WinChecks::Names.begin(), WinChecks::Names.end(), std::string(argv[2]));
        if (name == WinChecks::Names.end())
            return 2;
        WinChecks::driver = int(name - WinChecks::Names.begin());
        Search::Engine.setNumThreads(1);
        const char *memory = std::getenv("MEMORY_MB");
        Search::Engine.searcher()->setMemoryLimit(1024 * (memory ? std::atoi(memory) : 16));
        search(load(1, argv + 5),
               std::strtoull(argv[3], nullptr, 10),
               std::string(argv[4]) == "full" ? CandidateRange::FULL_BOARD
                                              : CandidateRange::SQUARE3_LINE4,
               out);
        Search::Engine.setNumThreads(0);
    }
    else
        return 2;
    std::printf(
        "fallback claims not proven %d, claims lost although their attack is safe %d, attacks "
        "without a counter-four that fail %d\n",
        unproven,
        lost,
        broken);
    return !complete || unproven || lost || broken;
}
