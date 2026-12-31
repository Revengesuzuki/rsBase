// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "update/update.hpp"

#include "db/safefile.hpp"
#include "update/json.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>

namespace rs::Update {

namespace fs = std::filesystem;

namespace {

constexpr const char* DAMAGED = "The downloaded file is damaged";
constexpr const char* UNREADABLE = "The answer could not be read";

fs::path upath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string utext(const fs::path& p) { const auto u = p.generic_u8string(); return std::string(u.begin(), u.end()); }

std::string encode(std::string_view s) {
    std::string o;
    for (const unsigned char c : s) {
        if (std::isalnum(c) || std::strchr("-_.~/:", c)) { o += char(c); continue; }
        static const char* hex = "0123456789ABCDEF";
        o += '%'; o += hex[c >> 4]; o += hex[c & 15];
    }
    return o;
}

std::string decode(const std::string& s) {
    auto digit = [](char h) { return h >= '0' && h <= '9' ? h - '0' : h >= 'A' && h <= 'F' ? h - 'A' + 10 : h >= 'a' && h <= 'f' ? h - 'a' + 10 : -1; };
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && digit(s[i + 1]) >= 0 && digit(s[i + 2]) >= 0) { o += char(digit(s[i + 1]) * 16 + digit(s[i + 2])); i += 2; }
        else o += s[i];
    }
    return o;
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

// "v2.9.0" or "2.9.0"
std::optional<std::array<uint32_t, 3>> numbers(std::string_view v) {
    if (!v.empty() && v[0] == 'v') v.remove_prefix(1);
    std::array<uint32_t, 3> n{};
    for (int k = 0; k < 3; ++k) {
        size_t i = 0;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9' && i < 7) n[size_t(k)] = n[size_t(k)] * 10 + uint32_t(v[i++] - '0');
        if (i == 0) return std::nullopt;
        v.remove_prefix(i);
        if (k < 2) { if (v.empty() || v[0] != '.') return std::nullopt; v.remove_prefix(1); }
    }
    if (!v.empty()) return std::nullopt;
    return n;
}

bool is_sum(std::string_view s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// The text of a line without Markdown
std::string plain_line(std::string_view s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '`' || (c == '*' && i + 1 < s.size() && s[i + 1] == '*')) { i += c == '*'; continue; }
        if (c == '[' || (c == '!' && i + 1 < s.size() && s[i + 1] == '[')) {   // [text](address) and pictures
            const size_t a = c == '!' ? i + 2 : i + 1, m = s.find("](", a), e = m == std::string_view::npos ? m : s.find(')', m);
            if (e != std::string_view::npos && s.substr(a, m - a).find('[') == std::string_view::npos) {
                if (c == '[') o += plain_line(s.substr(a, m - a));
                i = e;
                continue;
            }
        }
        if (c == '<') {   // <sub>, <br>; "a < b" stays
            const size_t e = s.find('>', i);
            if (e != std::string_view::npos && i + 1 < s.size() && (std::isalpha(static_cast<unsigned char>(s[i + 1])) || s[i + 1] == '/')) { i = e; continue; }
        }
        o += c;
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}

// ---- the files

// One file that is replaced: its path below root, and whether root had one
struct Entry { std::string path; bool had; };

struct Journal { std::vector<Entry> list; bool started = false, done = false; };

constexpr const char* HEAD = "rsbase-update 1";

Journal read_journal(const fs::path& work) {
    Journal j;
    std::istringstream in(read_file(work / "journal"));
    std::string line;
    if (!std::getline(in, line) || line != HEAD) return j;
    while (std::getline(in, line)) {
        if (line == "go") j.started = true;
        else if (line == "done") j.done = true;
        else if (!j.started && line.size() > 2 && line[1] == '\t') j.list.push_back({decode(line.substr(2)), line[0] == '1'});
    }
    return j;
}

bool write_journal(const fs::path& work, const std::string& text, std::ios::openmode mode) {
    std::ofstream f(work / "journal", std::ios::binary | mode);
    f << text;
    f.close();
    return bool(f) && db::sync_file(work / "journal");
}

// A virus scanner or the search index can hold a file for a moment, so a failed rename is tried again for a while.
bool move_file(const fs::path& from, const fs::path& to, std::string& err) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    for (int n = 0; ; ++n) {
        fs::rename(from, to, ec);
        if (!ec) return true;
        if (n == 10 || !fs::exists(fs::symlink_status(from))) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    err = utext(to.filename()) + ": " + ec.message();
    return false;
}

bool there(const fs::path& p) { std::error_code ec; return fs::exists(fs::symlink_status(p, ec)); }

// Everything in work/new: files, and a bundle of the Mac (a folder named *.app) as one piece
std::vector<std::string> new_files(const fs::path& dir) {
    std::vector<std::string> out;
    for (auto it = fs::recursive_directory_iterator(dir); it != fs::recursive_directory_iterator(); ++it) {
        const bool bundle = it->is_directory() && it->path().extension() == ".app";
        if (it->is_directory() && !it->is_symlink() && !bundle) continue;
        if (bundle) it.disable_recursion_pending();
        out.push_back(utext(it->path().lexically_relative(dir)));
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

// ------------------------------------------------------------------ SHA-256

void Sha256::block(const uint8_t* p) {
    static constexpr uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; ++i) {
        const uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + (std::rotr(a, 7) ^ std::rotr(a, 18) ^ a >> 3) + w[i - 7] + (std::rotr(b, 17) ^ std::rotr(b, 19) ^ b >> 10);
    }
    auto v = h_;
    for (int i = 0; i < 64; ++i) {
        const uint32_t e = v[4], a = v[0];
        const uint32_t t1 = v[7] + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & v[5]) ^ (~e & v[6])) + K[i] + w[i];
        const uint32_t t2 = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
        v = {t1 + t2, v[0], v[1], v[2], v[3] + t1, v[4], v[5], v[6]};
    }
    for (size_t i = 0; i < 8; ++i) h_[i] += v[i];
}

void Sha256::add(const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    len_ += n;
    while (n) {
        if (used_ == 0 && n >= 64) { block(p); p += 64; n -= 64; continue; }
        const size_t k = std::min(n, 64 - used_);
        std::memcpy(buf_.data() + used_, p, k);
        used_ += k; p += k; n -= k;
        if (used_ == 64) { block(buf_.data()); used_ = 0; }
    }
}

std::string Sha256::hex() {
    const uint64_t bits = len_ * 8;
    const uint8_t one = 0x80, zero = 0;
    add(&one, 1);
    while (used_ != 56) add(&zero, 1);
    uint8_t end[8];
    for (int i = 0; i < 8; ++i) end[i] = uint8_t(bits >> (56 - 8 * i));
    add(end, 8);
    std::string s;
    for (const uint32_t x : h_) for (int k = 28; k >= 0; k -= 4) s += "0123456789abcdef"[x >> k & 15];
    return s;
}

std::string sha256_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    Sha256 h;
    std::vector<char> buf(1 << 20);
    while (f.read(buf.data(), std::streamsize(buf.size())) || f.gcount()) h.add(buf.data(), size_t(f.gcount()));
    return f.bad() ? std::string() : h.hex();
}

// ------------------------------------------------------------------ which release

std::string package_name(const std::string& system) {
    const char* end = system.rfind("windows", 0) == 0 ? ".zip" : system.rfind("macos", 0) == 0 ? ".dmg" : ".tar.gz";
    return "rsBase-" + system + "-small" + end;
}

std::string plain_notes(std::string_view md) {
    std::vector<std::string> out;
    std::string heading;   // written only when something follows it: the one above the table of files goes with it
    bool code = false;
    while (!md.empty()) {
        const size_t e = md.find('\n');
        std::string_view line = md.substr(0, e);
        md.remove_prefix(e == std::string_view::npos ? md.size() : e + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        size_t in = 0;
        while (in < line.size() && line[in] == ' ') ++in;
        std::string_view s = line.substr(in);
        if (s.rfind("```", 0) == 0) { code = !code; continue; }
        if (s.empty() || s[0] == '|') { if (!out.empty() && !out.back().empty()) out.emplace_back(); continue; }
        if (!code && s[0] == '#') {
            while (!s.empty() && (s[0] == '#' || s[0] == ' ')) s.remove_prefix(1);
            heading = plain_line(s);
            continue;
        }
        const bool item = !code && s.size() > 2 && (s[0] == '-' || s[0] == '*' || s[0] == '+') && s[1] == ' ';
        std::string text = code ? std::string(s) : plain_line(item ? s.substr(2) : s);
        if (text.empty()) continue;
        if (!heading.empty()) {
            if (!out.empty() && !out.back().empty()) out.emplace_back();
            out.push_back(std::move(heading));
            heading.clear();
        }
        if (item) out.push_back((in >= 2 ? "   • " : "• ") + text);
        else if (!code && !out.empty() && !out.back().empty() && in >= 2) out.back() += ' ' + text;   // the item goes on
        else out.push_back(std::move(text));
    }
    while (!out.empty() && out.back().empty()) out.pop_back();
    std::string s;
    for (size_t i = 0; i < out.size(); ++i) { if (i) s += '\n'; s += out[i]; }
    return s;
}

std::optional<Release> newest(std::string_view json, const std::string& own, const std::string& system, std::string& err) {
    err.clear();
    const auto v = Json::parse(json);
    if (!v || v->kind != Json::Value::Object || (*v)["tag_name"].kind != Json::Value::String) { err = UNREADABLE; return std::nullopt; }
    if ((*v)["draft"].truth || (*v)["prerelease"].truth) return std::nullopt;
    const std::string& tag = (*v)["tag_name"].text;
    if (tag.find('-') != std::string::npos) return std::nullopt;   // v3.0.0-rc.1
    const auto theirs = numbers(tag), mine = numbers(own.substr(0, own.find('-')));
    if (!theirs || !mine) { err = UNREADABLE; return std::nullopt; }
    // a pre-release of a version is older than the version
    if (*theirs < *mine || (*theirs == *mine && own.find('-') == std::string::npos)) return std::nullopt;
    Release r;
    r.version = std::to_string((*theirs)[0]) + '.' + std::to_string((*theirs)[1]) + '.' + std::to_string((*theirs)[2]);
    r.notes = plain_notes((*v)["body"].text);
    const std::string want = package_name(system);
    for (const Json::Value& a : (*v)["assets"].items) {
        if (a["name"].text != want || a["state"].text != "uploaded" || a["size"].number < 1) continue;
        r.name = want;
        r.size = uint64_t(a["size"].number);
        const std::string& d = a["digest"].text;
        if (d.rfind("sha256:", 0) == 0 && is_sum(d.substr(7))) r.sha256 = d.substr(7);
    }
    return r;
}

bool verify(const fs::path& file, uint64_t size, const std::string& digest, const std::string& sums, std::string& err) {
    std::error_code ec;
    const uint64_t have = fs::file_size(file, ec);
    if (ec || have != size) { err = DAMAGED; return false; }
    const std::string name = utext(file.filename());
    std::string listed, line;
    std::istringstream in(sums);
    while (std::getline(in, line)) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        // "<sum>  <name>", or "<sum> *<name>" from a Windows machine
        if (line.size() > 66 && line.substr(66) == name && is_sum(line.substr(0, 64))) listed = line.substr(0, 64);
    }
    if (listed.empty() || (!digest.empty() && digest != listed) || sha256_file(file) != listed) { err = DAMAGED; return false; }
    return true;
}

// ------------------------------------------------------------------ putting it in place

bool keeps_own(std::string_view path) {
    for (const std::string_view d : {"databases/", "tablebases/", "engine/books/"}) if (path.substr(0, d.size()) == d) return true;
    return false;
}

bool undo(const fs::path& work, const fs::path& root, std::string& err, bool finished) {
    const Journal j = read_journal(work);
    if (!j.started || (j.done && !finished)) return true;
    bool ok = true;
    // from the last to the first, so that the program is back before anything else
    for (auto e = j.list.rbegin(); e != j.list.rend(); ++e) {
        const fs::path p = upath(e->path), at = root / p, old = work / "old" / p, fresh = work / "new" / p;
        if (e->had ? !there(old) : there(fresh) || !there(at)) continue;   // this one was not reached
        if (there(at) && !there(fresh)) ok &= move_file(at, fresh, err);
        if (e->had) ok &= move_file(old, at, err);
    }
    if (ok) { std::error_code ec; fs::remove(work / "journal", ec); }
    return ok;
}

bool install(const fs::path& work, const fs::path& root, const std::string& last, std::string& err) {
    std::vector<Entry> list;
    try {
        for (std::string& f : new_files(work / "new")) {
            const bool had = there(root / upath(f));
            if (had && keeps_own(f)) continue;
            if (had && fs::is_directory(root / upath(f)) != fs::is_directory(work / "new" / upath(f))) { err = f + ": is a folder"; return false; }
            list.push_back({std::move(f), had});
        }
    } catch (const fs::filesystem_error& e) { err = e.code().message(); return false; }
    std::stable_partition(list.begin(), list.end(), [&](const Entry& e) { return e.path != last; });
    if (list.empty() || list.back().path != last) { err = "The package has no " + last; return false; }

    std::string text = std::string(HEAD) + '\n';
    for (const Entry& e : list) text += std::string(e.had ? "1" : "0") + '\t' + encode(e.path) + '\n';
    if (!write_journal(work, text + "go\n", std::ios::trunc)) { err = "The disk is full"; return false; }
    db::sync_dir(work);
    auto taken_back = [&](bool finished = false) {
        std::string why;
        if (!undo(work, root, why, finished)) err += "; " + why;
        return false;
    };
    for (const Entry& e : list) {
        const fs::path p = upath(e.path);
        bool kept = !e.had;
#ifndef _WIN32
        // The old program keeps a second name, and the rename then replaces it in one step: there is no moment without
        // a program. Windows does not replace one that runs.
        if (e.had && e.path == last) {
            std::error_code ec;
            fs::create_directories((work / "old" / p).parent_path(), ec);
            fs::create_hard_link(root / p, work / "old" / p, ec);
            kept = !ec;
        }
#endif
        if ((kept || move_file(root / p, work / "old" / p, err)) && move_file(work / "new" / p, root / p, err)) continue;
        return taken_back();
    }
    db::sync_dir(root);
    if (write_journal(work, "done\n", std::ios::app)) return true;
    err = "The disk is full";
    return taken_back(true);   // the line may stand in the journal although it did not reach the disk
}

// ------------------------------------------------------------------ waiting for the next start

namespace {

constexpr const char* SEAL = "rsbase-ready 1";

// Every file below work/new with its SHA-256. A link counts with its target, and is not followed.
std::string sums_of(const fs::path& dir, bool to_disk) {
    std::vector<std::string> lines;
    for (auto it = fs::recursive_directory_iterator(dir); it != fs::recursive_directory_iterator(); ++it) {
        const fs::path& p = it->path();
        std::string sum;
        if (it->is_symlink()) { Sha256 h; const std::string to = utext(fs::read_symlink(p)); h.add(to.data(), to.size()); sum = h.hex(); }
        else if (it->is_regular_file()) {
            if (to_disk) db::sync_file(p);   // where it cannot, the comparison at the next start tells
            sum = sha256_file(p);
        } else {
            if (to_disk) db::sync_dir(p);
            continue;
        }
        if (sum.empty()) return {};
        lines.push_back(sum + ' ' + encode(utext(p.lexically_relative(dir))) + '\n');
    }
    std::sort(lines.begin(), lines.end());
    std::string s;
    for (const std::string& l : lines) s += l;
    return s;
}

} // namespace

bool seal(const fs::path& work, const std::string& version, std::string& err) {
    try {
        if (!numbers(version)) { err = UNREADABLE; return false; }
        const std::string sums = sums_of(work / "new", true);
        if (sums.empty()) { err = DAMAGED; return false; }
        db::sync_dir(work / "new");
        std::ofstream f(work / "ready.part", std::ios::binary);
        f << SEAL << '\n' << version << '\n' << sums;
        f.close();
        if (!f || !db::sync_file(work / "ready.part")) { err = "The disk is full"; return false; }
        fs::rename(work / "ready.part", work / "ready");
        db::sync_dir(work);
        return true;
    } catch (const fs::filesystem_error& e) { err = e.code().message(); return false; }
}

std::string sealed(const fs::path& work, const std::string& own, std::string& err) {
    std::istringstream in(read_file(work / "ready"));
    std::string head, version;
    std::getline(in, head);
    std::getline(in, version);
    const auto theirs = numbers(version), mine = numbers(own.substr(0, own.find('-')));
    // Somebody may have unpacked a newer rsBase over this one since then.
    if (head != SEAL || !theirs || !mine || *theirs < *mine || (*theirs == *mine && own.find('-') == std::string::npos)) { err = DAMAGED; return {}; }
    const std::string sums(std::istreambuf_iterator<char>(in), {});
    try {
        if (!sums.empty() && sums == sums_of(work / "new", false)) return version;
    } catch (const fs::filesystem_error&) {}   // a file is missing or cannot be read
    err = DAMAGED;
    return {};
}

// ------------------------------------------------------------------ the command

void command(const std::string& line, std::ostream& out) {
    std::istringstream in(line);
    std::string what, x, err;
    std::vector<std::string> a;
    in >> what;
    while (in >> x) a.push_back(decode(x));
    auto num = [](const std::string& s) { return uint64_t(std::strtoull(s.c_str(), nullptr, 10)); };
    auto sum = [](const std::string& s) { return s == "-" ? std::string() : s; };
    if (what == "newest" && a.size() == 3) {
        const auto r = newest(read_file(upath(a[2])), a[0], a[1], err);
        if (r) out << "newest " << r->version << ' ' << (r->name.empty() ? "-" : encode(r->name)) << ' ' << r->size << ' ' << (r->sha256.empty() ? "-" : r->sha256) << ' ' << encode(r->notes) << std::endl;
        else if (err.empty()) out << "newest none" << std::endl;
    } else if (what == "verify" && a.size() == 4) {
        if (verify(upath(a[0]), num(a[1]), sum(a[2]), read_file(upath(a[3])), err)) out << "verified" << std::endl;
    } else if (what == "install" && a.size() == 3) {
        if (install(upath(a[0]), upath(a[1]), a[2], err)) out << "installed" << std::endl;
    } else if ((what == "undo" || what == "back") && a.size() == 2) {
        if (undo(upath(a[0]), upath(a[1]), err, what == "back")) out << "undone" << std::endl;
    } else if (what == "seal" && a.size() == 2) {
        if (seal(upath(a[0]), a[1], err)) out << "sealed " << a[1] << std::endl;
    } else if (what == "sealed" && a.size() == 2) {
        const std::string v = sealed(upath(a[0]), a[1], err);
        if (!v.empty()) out << "sealed " << v << std::endl;
    } else err = "usage: update newest | verify | install | undo | back | seal | sealed";
    if (!err.empty()) out << "error " << err << std::endl;
}

} // namespace rs::Update
