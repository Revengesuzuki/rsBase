// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// DGT board mode. The protocol on stdin/stdout has one command or event per line:
//
//   app -> rsengine                       rsengine -> app
//   (after "dgt")                         dgt ready
//   ports                                 port <name> usb|other <system name> ... then "ports end"
//   open <name> | open auto               opened <name> <version> | error <text>
//                                          ("auto" tries every USB serial port and takes the first DGT board)
//   position startpos|fen <fen> [moves ...]   state in-sync|differs (only when a board is open)
//   close                                 closed
//   quit
//
//   events while a board is open:
//   board <FEN piece field>    the settled board changed (seen from White's side; "?" = not a chess piece)
//   move <uci>                 the board now shows the game after this legal move; the move is added to the game
//   takeback                   the board shows the game before its last move; that move is removed
//   newgame                    the board shows the starting position; the game starts again from it
//   state in-sync|differs      whether the board matches the game (sent when it changes)
//   closed <reason>            the board was unplugged or stopped answering
//
// A move made on the board is accepted when the board has not changed for 300 ms and shows the position after a legal
// move. If the next settled board shows the position after a different legal move from the same earlier position, the
// move is replaced: "takeback", then "move". This happens when the rook is moved first in castling, or when a piece
// was put on the wrong square and then corrected. The board may stand either way round; the starting position shows
// which.
#include "dgt.hpp"
#include "serial.hpp"
#include "../core/movegen.hpp"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <istream>
#include <mutex>
#include <ostream>
#include <sstream>
#include <thread>

namespace rs::dgt {

namespace {

constexpr int DEBOUNCE_MS = 300;       // a board that has not changed for this long counts as settled
constexpr int HEARTBEAT_MS = 3000;     // ask for the whole board this often, to catch lost updates and unplugging
constexpr int ANSWER_MS = 2000;        // a board dump that takes longer than this counts as missed
constexpr int MISSES_TO_CLOSE = 3;
constexpr int OPEN_WAIT_MS = 2000;     // how long a port may take to answer like a DGT board

int piece_from_dgt(uint8_t code) {
    static const int map[13] = { NO_PIECE, W_PAWN, W_ROOK, W_KNIGHT, W_BISHOP, W_KING, W_QUEEN,
                                 B_PAWN, B_ROOK, B_KNIGHT, B_BISHOP, B_KING, B_QUEEN };
    return code < 13 ? map[code] : UNKNOWN_PIECE;
}

using Clock = std::chrono::steady_clock;
int64_t ms_since(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}

} // namespace

void Parser::feed(const uint8_t* bytes, int n, std::vector<Message>& out) {
    buf_.insert(buf_.end(), bytes, bytes + n);
    size_t pos = 0;
    while (buf_.size() - pos >= 3) {
        if (!(buf_[pos] & 0x80)) { ++pos; continue; }   // not the start of a message: skip to the next one
        const size_t len = (size_t(buf_[pos + 1] & 0x7f) << 7) | size_t(buf_[pos + 2] & 0x7f);
        if (len < 3 || len > 4096 || (buf_[pos + 1] & 0x80) || (buf_[pos + 2] & 0x80)) { ++pos; continue; }
        if (buf_.size() - pos < len) break;
        Message m;
        m.id = uint8_t(buf_[pos] & 0x7f);
        m.data.assign(buf_.begin() + long(pos) + 3, buf_.begin() + long(pos + len));
        out.push_back(std::move(m));
        pos += len;
    }
    buf_.erase(buf_.begin(), buf_.begin() + long(pos));
    if (buf_.size() > 8192) buf_.clear();   // garbage, so this is probably not a DGT board
}

Placement placement_from_dump(const uint8_t* data, bool rotated) {
    Placement p;
    for (int i = 0; i < 64; ++i) {
        const int sq = (7 - i / 8) * 8 + i % 8;   // the dump starts at a8
        p[rotated ? 63 - sq : sq] = piece_from_dgt(data[i]);
    }
    return p;
}

Placement placement_of(const Position& pos) {
    Placement p;
    for (int s = 0; s < 64; ++s) p[s] = int(pos.piece_on(Square(s)));
    return p;
}

Placement rotate(const Placement& p) {
    Placement r;
    for (int s = 0; s < 64; ++s) r[63 - s] = p[s];
    return r;
}

std::string placement_fen(const Placement& p) {
    static const char* chars = " PNBRQK  pnbrqk";
    std::string fen;
    for (int r = 7; r >= 0; --r) {
        int empty = 0;
        for (int f = 0; f < 8; ++f) {
            const int pc = p[r * 8 + f];
            if (pc == NO_PIECE) { ++empty; continue; }
            if (empty) { fen += char('0' + empty); empty = 0; }
            fen += pc == UNKNOWN_PIECE ? '?' : chars[pc];
        }
        if (empty) fen += char('0' + empty);
        if (r) fen += '/';
    }
    return fen;
}

Tracker::Tracker() : start_fen_(Position::START_FEN) {}

bool Tracker::set_position(const std::string& args) {
    std::istringstream is(args);
    std::string token, fen;
    is >> token;
    if (token == "startpos") {
        fen = Position::START_FEN;
        is >> token;
    } else if (token == "fen") {
        while (is >> token && token != "moves") fen += (fen.empty() ? "" : " ") + token;
    } else {
        return false;
    }
    Position pos;
    if (!pos.set_fen(fen)) return false;
    std::vector<Move> moves;
    if (token == "moves") {
        while (is >> token) {
            const Move m = pos.parse_uci_move(token);
            if (m == MOVE_NONE) break;
            pos.do_move_internal(m);
            moves.push_back(m);
        }
    }
    // the app sends the game back after every move of the board; the last move is still the board's then
    if (fen != start_fen_ || moves != moves_) last_from_board_ = false;
    start_fen_ = fen;
    moves_ = std::move(moves);
    last_state_.clear();   // so that the state is reported again for the new game
    return true;
}

void Tracker::build(Position& pos, int n_moves) const {
    pos.set_fen(start_fen_);
    for (int i = 0; i < n_moves; ++i) pos.do_move_internal(moves_[size_t(i)]);
}

std::string Tracker::state_line(bool in_sync) {
    const std::string s = in_sync ? "state in-sync" : "state differs";
    if (s == last_state_) return "";
    last_state_ = s;
    return s;
}

std::vector<std::string> Tracker::on_board(const Placement& raw, bool allow_moves) {
    std::vector<std::string> out;
    auto finish = [&](bool in_sync) {
        const std::string s = state_line(in_sync);
        if (!s.empty()) out.push_back(s);
        return out;
    };

    Position start;
    start.set_fen(Position::START_FEN);
    const Placement start_p = placement_of(start);
    if (raw == start_p) rotated_ = false;
    else if (rotate(raw) == start_p) rotated_ = true;
    const Placement board = oriented(raw);

    Position pos;
    build(pos, int(moves_.size()));
    if (placement_of(pos) == board) return finish(true);
    if (!allow_moves) return finish(false);

    // looks for a legal move that leads from the position to the board
    auto find_move = [&](Position& from, Move skip) {
        MoveList ml;
        MoveGen::generate_legal(from, ml);
        for (int i = 0; i < ml.size(); ++i) {
            if (ml[i] == skip) continue;
            StateInfo st;
            from.do_move(ml[i], st);
            const bool same = placement_of(from) == board;
            from.undo_move(ml[i]);
            if (same) return ml[i];
        }
        return MOVE_NONE;
    };
    if (const Move m = find_move(pos, MOVE_NONE); m != MOVE_NONE) {
        moves_.push_back(m);
        last_from_board_ = true;
        out.push_back("move " + move_to_uci(m));
        return finish(true);
    }

    if (!moves_.empty()) {
        Position prev;
        build(prev, int(moves_.size()) - 1);
        if (placement_of(prev) == board) {
            moves_.pop_back();
            last_from_board_ = false;
            out.push_back("takeback");
            return finish(true);
        }
        // The last move read from the board was only an intermediate state (the rook moved first in castling, or a
        // piece corrected later), so replace it.
        if (last_from_board_) {
            if (const Move m = find_move(prev, moves_.back()); m != MOVE_NONE) {
                moves_.back() = m;
                out.push_back("takeback");
                out.push_back("move " + move_to_uci(m));
                return finish(true);
            }
        }
    }

    if (board == start_p && (start_fen_ != Position::START_FEN || !moves_.empty())) {
        start_fen_ = Position::START_FEN;
        moves_.clear();
        last_from_board_ = false;
        out.push_back("newgame");
        return finish(true);
    }
    return finish(false);
}

// ---------------------------------------------------------------------------------------------------------------

namespace {

class Session {
public:
    Session(std::istream& in, std::ostream& out) : in_(in), out_(out) {}

    void run() {
        say("dgt ready");
        std::thread reader([this] {
            std::string line;
            while (std::getline(in_, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                push(line);
                if (line == "quit") return;
            }
            push("quit");
        });
        bool done = false;
        while (!done) {
            std::string cmd;
            if (pop(cmd, port_.is_open() ? 0 : 100)) done = !handle(cmd);
            if (port_.is_open()) poll_board(30);
        }
        port_.close();
        reader.join();
    }

private:
    void push(const std::string& line) {
        std::lock_guard<std::mutex> lk(m_);
        queue_.push_back(line);
        cv_.notify_one();
    }
    bool pop(std::string& line, int wait_ms) {
        std::unique_lock<std::mutex> lk(m_);
        if (queue_.empty() && wait_ms > 0) cv_.wait_for(lk, std::chrono::milliseconds(wait_ms));
        if (queue_.empty()) return false;
        line = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }
    void say(const std::string& line) { out_ << line << std::endl; }

    bool send(uint8_t cmd) {
        if (port_.write(&cmd, 1)) return true;
        lost("write failed");
        return false;
    }

    void lost(const std::string& why) {
        port_.close();
        have_board_ = false;
        say("closed " + why);
    }

    // returns false on "quit"
    bool handle(const std::string& line) {
        std::istringstream is(line);
        std::string cmd;
        is >> cmd;
        if (cmd.empty()) return true;
        if (cmd == "quit") return false;
        if (cmd == "ports") {
            for (const auto& p : serial::list_ports())
                say("port " + p.name + (p.usb ? " usb " : " other ") + p.device);
            say("ports end");
        } else if (cmd == "open") {
            std::string name;
            is >> name;
            open(name);
        } else if (cmd == "close") {
            port_.close();
            have_board_ = false;
            say("closed");
        } else if (cmd == "position") {
            std::string rest;
            std::getline(is, rest);
            if (!tracker_.set_position(rest)) { say("error bad position"); return true; }
            if (have_board_) for (const auto& l : tracker_.on_board(last_raw_, false)) say(l);
        } else {
            say("error unknown command " + cmd);
        }
        return true;
    }

    void open(const std::string& name) {
        port_.close();
        have_board_ = false;
        std::vector<std::string> names;
        if (name == "auto") {
            for (const auto& p : serial::list_ports()) if (p.usb) names.push_back(p.name);
            if (names.empty()) { say("error no USB serial port found: is the board plugged in?"); return; }
        } else {
            names.push_back(name);
        }
        std::string last_error;
        for (const auto& n : names) {
            std::string err;
            if (!port_.open(n, err)) { last_error = n + ": " + err; continue; }
            if (try_board()) {
                say("opened " + n + " " + (version_.empty() ? "-" : version_));
                report(last_raw_, false);   // for the first board, report only whether it matches the game
                return;
            }
            port_.close();
            last_error = "no DGT board answered on " + n;
        }
        say("error " + last_error);
    }

    // Wakes the board up and waits for its answer. On success the first board dump has been handled.
    bool try_board() {
        parser_ = Parser();
        version_.clear();
        const uint8_t hello[] = { CMD_RESET, CMD_SEND_VERSION, CMD_SEND_BOARD };
        if (!port_.write(hello, int(sizeof(hello)))) return false;
        const auto t0 = Clock::now();
        while (ms_since(t0) < OPEN_WAIT_MS && port_.is_open()) {
            poll_board(50);
            if (have_board_) {
                const uint8_t upd = CMD_UPDATE_BOARD;   // from here on the board reports every change
                return port_.write(&upd, 1);
            }
        }
        return false;
    }

    void poll_board(int wait_ms) {
        uint8_t buf[512];
        const int n = port_.read(buf, int(sizeof(buf)), wait_ms);
        if (n < 0) { lost("unplugged"); return; }
        if (n > 0) {
            std::vector<Message> msgs;
            parser_.feed(buf, n, msgs);
            for (const auto& m : msgs) on_message(m);
        }
        if (!port_.is_open() || !have_board_) return;
        if (dirty_ && ms_since(last_change_) >= DEBOUNCE_MS) {
            dirty_ = false;
            request_dump();
        } else if (!awaiting_ && ms_since(last_dump_) >= HEARTBEAT_MS) {
            request_dump();
        } else if (awaiting_ && ms_since(asked_) >= ANSWER_MS) {
            awaiting_ = false;
            last_dump_ = Clock::now();
            if (++misses_ >= MISSES_TO_CLOSE) lost("no answer from the board");
        }
    }

    void report(const Placement& raw, bool allow_moves) {
        processed_ = raw;
        const auto events = tracker_.on_board(raw, allow_moves);
        say("board " + placement_fen(tracker_.oriented(raw)));
        for (const auto& l : events) say(l);
    }

    void request_dump() {
        if (!send(CMD_SEND_BOARD)) return;
        awaiting_ = true;
        asked_ = Clock::now();
    }

    void on_message(const Message& m) {
        if (m.id == MSG_VERSION && m.data.size() >= 2) {
            version_ = std::to_string(m.data[0]) + "." + std::to_string(m.data[1]);
        } else if (m.id == MSG_FIELD_UPDATE) {
            dirty_ = true;
            last_change_ = Clock::now();
        } else if (m.id == MSG_BOARD_DUMP && m.data.size() >= 64) {
            awaiting_ = false;
            misses_ = 0;
            last_dump_ = Clock::now();
            const Placement raw = placement_from_dump(m.data.data(), false);
            last_raw_ = raw;
            if (!have_board_) { have_board_ = true; return; }   // open() reports it after "opened"
            if (dirty_) return;   // still changing, so wait for the settled board
            if (raw == processed_) return;
            report(raw, true);
        }
    }

    std::istream& in_;
    std::ostream& out_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::string> queue_;

    serial::Port port_;
    Parser parser_;
    Tracker tracker_;
    std::string version_;
    Placement last_raw_{};     // the latest dump
    Placement processed_{};    // the latest settled board that the tracker has seen
    bool have_board_ = false;
    bool dirty_ = false;
    bool awaiting_ = false;
    int misses_ = 0;
    Clock::time_point last_change_ = Clock::now(), last_dump_ = Clock::now(), asked_ = Clock::now();
};

} // namespace

void run(std::istream& in, std::ostream& out) {
    Session(in, out).run();
}

} // namespace rs::dgt
