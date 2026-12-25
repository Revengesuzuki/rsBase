// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The update of rsBase (src/update): which release is newer, checking a download, and replacing the files. The last
// part is stopped after every single step, as a power cut would, and has to leave one whole version each time.
#include "../src/update/json.hpp"
#include "../src/update/update.hpp"
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace Json = rs::Json;
using namespace rs::Update;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) ++g_passed; else { ++g_failed; std::cout << "[FAIL] " << (msg) << " (line " << __LINE__ << ")\n"; } } while (0)

// Names in this file are UTF-8, also on Windows
static fs::path u8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
static std::string text_of(const fs::path& p) { const auto u = p.generic_u8string(); return std::string(u.begin(), u.end()); }

static void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}
static std::string get(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
// Every file below a folder with its text
static std::map<std::string, std::string> tree(const fs::path& root) {
    std::map<std::string, std::string> m;
    for (const auto& e : fs::recursive_directory_iterator(root))
        if (e.is_regular_file() && e.path().generic_string().find("/update.tmp/") == std::string::npos) m[text_of(e.path().lexically_relative(root))] = get(e.path());
    return m;
}
static std::string run(const std::string& line) { std::ostringstream o; command(line, o); std::string s = o.str(); while (!s.empty() && s.back() == '\n') s.pop_back(); return s; }

static void test_json() {
    const auto v = Json::parse(R"( {"a": [1, -2.5e1, true, false, null, "x\n\"\u00e9\ud83d\ude00\\"], "b": {"c": {}}, "d": []} )");
    CHECK(v && (*v)["a"].items.size() == 6, "an object with a list");
    if (v) {
        CHECK((*v)["a"].items[1].number == -25 && (*v)["a"].items[2].truth && !(*v)["a"].items[3].truth && (*v)["a"].items[4].kind == Json::Value::Null, "numbers and words");
        CHECK((*v)["a"].items[5].text == "x\n\"\xC3\xA9\xF0\x9F\x98\x80\\", "escapes in a text");
        CHECK((*v)["b"]["c"].kind == Json::Value::Object && (*v)["no"]["such"]["field"].kind == Json::Value::Null, "fields, also missing ones");
    }
    CHECK(Json::parse(R"("\ud83dx")")->text == "\xEF\xBF\xBDx", "half a character");
    for (const char* bad : {"", "{", "{\"a\"}", "{\"a\":1,}", "[1,]", "[1 2]", "01", "1.", "-", "1e", "tru", "\"a", "\"\\x\"", "\"\\u12\"", "\"a\nb\"", "{} x", "nul"})
        CHECK(!Json::parse(bad), std::string("not JSON: ") + bad);
    CHECK(!Json::parse(std::string(100000, '[')), "nested too deeply");
    // cut anywhere, a good answer is a bad one
    const std::string good = R"({"tag_name":"v1.2.3","assets":[{"name":"x","size":12}],"body":"a\u0062"})";
    for (size_t n = 0; n < good.size(); ++n) CHECK(!Json::parse(good.substr(0, n)), "cut after " + std::to_string(n));
}

static void test_sha() {
    auto of = [](const std::string& s) { Sha256 h; h.add(s.data(), s.size()); return h.hex(); };
    CHECK(of("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 of nothing");
    CHECK(of("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of abc");
    CHECK(of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "SHA-256 of 56 letters");
    CHECK(of(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "SHA-256 of a million letters");
    std::string s;
    for (int i = 0; i < 700; ++i) s += char('a' + i * 7 % 26);
    for (size_t cut = 0; cut <= s.size(); cut += 13) {
        Sha256 h;
        h.add(s.data(), cut);
        h.add(s.data() + cut, s.size() - cut);
        CHECK(h.hex() == of(s), "in two parts, cut at " + std::to_string(cut));
    }
}

static std::string answer(const std::string& tag, const std::string& more = "", const std::string& digest = std::string(64, 'a')) {
    return "{\"tag_name\":\"" + tag + "\",\"draft\":false,\"prerelease\":false,\"body\":\"## New\\r\\n- one\"," + more +
           "\"assets\":[{\"name\":\"rsBase-linux-x64.tar.gz\",\"state\":\"uploaded\",\"size\":9},{\"name\":\"rsBase-linux-x64-small.tar.gz\",\"state\":\"uploaded\",\"size\":123456,\"digest\":\"sha256:" + digest + "\"}]}";
}

static void test_newest() {
    std::string err;
    auto r = newest(answer("v2.10.0"), "2.9.3", "linux-x64", err);
    CHECK(r && r->version == "2.10.0" && r->name == "rsBase-linux-x64-small.tar.gz" && r->size == 123456 && r->sha256 == std::string(64, 'a') && r->notes == "New\n• one", "a newer version, and its small package");
    for (const char* own : {"2.10.0", "2.10.1", "2.11.0", "3.0.0", "2.11.0-rc.1"}) CHECK(!newest(answer("v2.10.0"), own, "linux-x64", err) && err.empty(), std::string("not newer than ") + own);
    CHECK(newest(answer("v2.10.0"), "2.10.0-rc.2", "linux-x64", err).has_value(), "newer than its own pre-release");
    CHECK(!newest(answer("v3.0.0-rc.1"), "2.9.3", "linux-x64", err) && err.empty(), "a tag of a pre-release");
    std::string pre = answer("v3.0.0"), draft = pre;
    pre.replace(pre.find("\"prerelease\":false"), 18, "\"prerelease\":true");
    draft.replace(draft.find("\"draft\":false"), 13, "\"draft\":true");
    CHECK(!newest(pre, "2.9.3", "linux-x64", err) && err.empty(), "a pre-release does not count");
    CHECK(!newest(draft, "2.9.3", "linux-x64", err) && err.empty(), "a draft does not count");
    r = newest(answer("v3.0.0"), "2.9.3", "macos-arm64", err);
    CHECK(r && r->name.empty() && r->size == 0, "a release without a package for this system");
    CHECK(newest(answer("v3.0.0", "", "zz"), "2.9.3", "linux-x64", err)->sha256.empty(), "a digest that is none");
    for (const std::string& bad : {std::string("<html>"), std::string("[]"), std::string("{\"message\":\"API rate limit exceeded\"}"), answer("latest"), answer("v2.9"), answer("v2.9.0.1"), answer("v2..0")})
        CHECK(!newest(bad, "2.9.3", "linux-x64", err) && err == "The answer could not be read", "an answer that makes no sense: " + bad.substr(0, 40));
    CHECK(package_name("windows-x64") == "rsBase-windows-x64-small.zip" && package_name("macos-arm64") == "rsBase-macos-arm64-small.dmg", "names of the packages");
}

static void test_notes() {
    CHECK(plain_notes("Intro with **bold**, `code` and a [link](https://example.org/a).\n\n## Download\n\n| File | Size |\n|---|---|\n| [a](b) | 1 |\n\n## Fixed\n\n- First item\n  that goes on\n  - inner\n* Second <sub>x</sub>, 2 < 3\n\n![picture](x.png)\n") ==
          "Intro with bold, code and a link.\n\nFixed\n• First item that goes on\n   • inner\n• Second x, 2 < 3", "Markdown as plain text: [" +
          plain_notes("Intro with **bold**, `code` and a [link](https://example.org/a).\n\n## Download\n\n| File | Size |\n|---|---|\n| [a](b) | 1 |\n\n## Fixed\n\n- First item\n  that goes on\n  - inner\n* Second <sub>x</sub>, 2 < 3\n\n![picture](x.png)\n") + "]");
    CHECK(plain_notes("").empty() && plain_notes("# only\n\n| a |").empty(), "nothing to read");
    CHECK(plain_notes("```\n- a  **b**\n```") == "- a  **b**", "code stays as it is");
    CHECK(plain_notes("[a [b](c) <") == "[a b <", "brackets that do not close");
}

static void test_verify(const fs::path& dir) {
    const fs::path f = dir / "rsBase-linux-x64-small.tar.gz";
    put(f, "abc");
    const std::string sum = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", other(64, 'b');
    const std::string sums = other + "  rsBase-linux-x64.tar.gz\n" + sum + "  rsBase-linux-x64-small.tar.gz\n";
    std::string err;
    CHECK(verify(f, 3, sum, sums, err) && verify(f, 3, "", sums, err), "a whole file");
    CHECK(verify(f, 3, sum, sum + " *rsBase-linux-x64-small.tar.gz\r\n", err), "a list written on Windows");
    CHECK(!verify(f, 4, sum, sums, err) && err == "The downloaded file is damaged", "the size differs");
    CHECK(!verify(f, 3, other, sums, err), "GitHub's own sum differs from the list");
    CHECK(!verify(f, 3, sum, other + "  rsBase-linux-x64.tar.gz\n", err), "a file that the list does not have");
    CHECK(!verify(f, 3, "", "", err) && !verify(dir / "none", 3, "", sums, err), "no list, no file");
    put(f, "abd");
    CHECK(!verify(f, 3, sum, sums, err), "one letter differs");
    put(dir / u8("sums ü.txt"), sums);
    put(f, "abc");
    CHECK(run("verify " + f.generic_string() + " 3 - " + (dir / "sums").generic_string() + "%20%C3%BC.txt") == "verified", "the command, with a name outside ASCII");
}

// An installed version with things of the user's in it, and the new files beside it
static void set_up(const fs::path& root) {
    std::error_code ec;
    fs::remove_all(root, ec);
    put(root / "rsbase", "program 1");
    put(root / "README.md", "readme 1");
    put(root / "engine/rsengine-a", "engine 1");
    put(root / "engine/rsengine.rsnnue", "net 1");
    put(root / "engine/books/rsbook.bin", "book of the user");
    put(root / "engine/my other engine", "stays");
    put(root / "databases/Titled.pgn", "games with notes of the user");
    put(root / "databases/Mine.pgn", "my games");
    put(root / "databases/Puzzles.rspz", "puzzles");
    put(root / "tablebases/syzygy/KQvK.rtbw", "table");
    put(root / "rsBase data/store.json", "settings");
    const fs::path n = root / "update.tmp/new";
    put(n / "rsbase", "program 2");
    put(n / "README.md", "readme 2");
    put(n / "NOTICE", "notice 2");
    put(n / "engine/rsengine-a", "engine 2");
    put(n / "engine/rsengine.rsnnue", "net 2");
    put(n / "engine/books/rsbook.bin", "book 2");
    put(n / "engine/books/second.bin", "second book 2");
    put(n / u8("licenses/fonts/OFL ü.txt"), "licence 2");
    put(n / "databases/Titled.pgn", "games 2");
}

static void test_install(const fs::path& dir) {
    const fs::path root = dir / "rsBase with a space", work = root / "update.tmp";
    set_up(root);
    const auto before = tree(root);
    std::string err;
    CHECK(install(work, root, "rsbase", err), "installed: " + err);
    const auto after = tree(root);
    CHECK(after.at("rsbase") == "program 2" && after.at("engine/rsengine-a") == "engine 2" && after.at("engine/rsengine.rsnnue") == "net 2" && after.at("README.md") == "readme 2", "the program is the new one");
    CHECK(after.at("NOTICE") == "notice 2" && after.at("licenses/fonts/OFL ü.txt") == "licence 2" && after.at("engine/books/second.bin") == "second book 2", "files that were not there before");
    for (const char* own : {"engine/books/rsbook.bin", "engine/my other engine", "databases/Titled.pgn", "databases/Mine.pgn", "databases/Puzzles.rspz", "tablebases/syzygy/KQvK.rtbw", "rsBase data/store.json"})
        CHECK(after.at(own) == before.at(own), std::string("the user's file stays: ") + own);
    CHECK(after.size() == before.size() + 3, "nothing else came or went");
    CHECK(get(work / "old/rsbase") == "program 1" && get(work / "old/engine/rsengine-a") == "engine 1", "the old files are kept");
    CHECK(undo(work, root, err) && tree(root) == after, "a finished install is not taken back");
    CHECK(undo(work, root, err, true) && tree(root) == before, "unless the new version does not open: " + err);
    CHECK(undo(work, root, err, true) && tree(root) == before, "and only once");
    CHECK(install(work, root, "rsbase", err) && tree(root) == after, "installed again: " + err);

    // Stopped after every single rename: the journal is rebuilt and the first k steps are made by hand, as a power cut
    // would leave them.
    const std::vector<std::pair<std::string, bool>> steps = {{"NOTICE", false}, {"README.md", true}, {"engine/books/second.bin", false}, {"engine/rsengine-a", true}, {"engine/rsengine.rsnnue", true}, {"licenses/fonts/OFL ü.txt", false}, {"rsbase", true}};
    std::string journal = "rsbase-update 1\n";
    for (const auto& [f, had] : steps) journal += std::string(had ? "1" : "0") + "\t" + f + "\n";   // names need no code here but for the space
    journal.replace(journal.find("OFL ü"), std::string("OFL ü").size(), "OFL%20%C3%BC");
    int stops = 0;
    for (int k = 0; ; ++k) {
        set_up(root);
        put(work / "journal", journal + "go\n");
        int left = k;
        auto move = [&](const fs::path& a, const fs::path& b) { if (left == 0) return; --left; fs::create_directories(b.parent_path()); fs::rename(a, b); };
        for (const auto& [f, had] : steps) { if (had) move(root / u8(f), work / "old" / u8(f)); move(work / "new" / u8(f), root / u8(f)); }
        ++stops;
        CHECK(undo(work, root, err) && tree(root) == before, "stopped after step " + std::to_string(k) + ": " + err);
        CHECK(undo(work, root, err) && tree(root) == before, "taking it back twice changes nothing");
        // and the new files are all there for another try
        CHECK(install(work, root, "rsbase", err) && tree(root) == after, "the next try after step " + std::to_string(k) + ": " + err);
        if (left) break;
    }
    CHECK(stops == 13, "every step was tried: " + std::to_string(stops));

    // a list that was not finished: nothing had been moved
    set_up(root);
    put(work / "journal", journal);
    CHECK(undo(work, root, err) && tree(root) == before, "no \"go\" in the journal");
    put(work / "journal", "something else");
    CHECK(undo(work, root, err) && tree(root) == before, "a journal that is none");

    // a folder of the user's where a file has to go: refused before anything is moved
    set_up(root);
    fs::remove(root / "README.md");
    put(root / "README.md/x", "folder");
    const auto odd = tree(root);
    CHECK(!install(work, root, "rsbase", err) && !err.empty() && tree(root) == odd, "a folder in the way: " + err);
    set_up(root);
    CHECK(!install(work, root, "rsbase.exe", err) && tree(root) == before, "a package without the program: " + err);
    fs::remove_all(work);
    CHECK(!install(work, root, "rsbase", err) && tree(root) == before, "no new files: " + err);

#ifndef _WIN32
    // a file that cannot be moved in the middle: what was done is taken back
    set_up(root);
    put(root / "licenses", "a file where the package has a folder");
    const auto blocked = tree(root);
    CHECK(!install(work, root, "rsbase", err) && tree(root) == blocked, "stopped in the middle and taken back: " + err);
    fs::remove(root / "licenses");
#endif

    // the bundle of the Mac is one piece
    const fs::path apps = dir / "Applications", w = apps / ".update";
    put(apps / "rsBase.app/Contents/MacOS/rsbase", "program 1");
    put(apps / "rsBase.app/Contents/old file", "1");
    put(apps / "Other.app/Contents/x", "other");
    put(w / "new/rsBase.app/Contents/MacOS/rsbase", "program 2");
    CHECK(run("install " + w.generic_string() + " " + apps.generic_string() + " rsBase.app") == "installed", "a bundle");
    CHECK(get(apps / "rsBase.app/Contents/MacOS/rsbase") == "program 2" && !fs::exists(apps / "rsBase.app/Contents/old file") && get(apps / "Other.app/Contents/x") == "other" && get(w / "old/rsBase.app/Contents/old file") == "1", "the whole bundle was replaced");
    put(w / "journal", "rsbase-update 1\n1\trsBase.app\ngo\n");
    CHECK(run("undo " + w.generic_string() + " " + apps.generic_string()) == "undone" && get(apps / "rsBase.app/Contents/MacOS/rsbase") == "program 1", "and put back");
    CHECK(run("install x").rfind("error", 0) == 0 && run("").rfind("error", 0) == 0, "a command without its arguments");
}

// A version that waits in the work folder for the next start
static void test_seal(const fs::path& dir) {
    const fs::path root = dir / "waiting", work = root / "update.tmp";
    std::string err;
    set_up(root);
    CHECK(sealed(work, "2.10.0", err).empty() && !err.empty(), "nothing was sealed");
    CHECK(!seal(work, "2.11", err) && !fs::exists(work / "ready"), "a version that is none");
    CHECK(seal(work, "2.11.0", err) && sealed(work, "2.10.0", err) == "2.11.0", "sealed: " + err);
    CHECK(sealed(work, "2.11.0-rc.1", err) == "2.11.0" && sealed(work, "2.11.0", err).empty() && sealed(work, "2.12.0", err).empty(), "only when it is newer than this program");
    // what a power cut, a virus scanner or a careless hand can do to it
    const auto broken = [&](const char* what, const std::function<void()>& harm) {
        set_up(root);
        CHECK(seal(work, "2.11.0", err), err);
        harm();
        err.clear();
        CHECK(sealed(work, "2.10.0", err).empty() && err == "The downloaded file is damaged", what);
    };
    broken("a file is gone", [&] { fs::remove(work / "new/engine/rsengine-a"); });
    broken("a file is empty", [&] { std::ofstream(work / "new/rsbase", std::ios::trunc); });
    broken("one letter differs", [&] { put(work / "new/rsbase", "program 3"); });
    broken("a file too many", [&] { put(work / "new/extra", "x"); });
    broken("the list ends too early", [&] { fs::resize_file(work / "ready", fs::file_size(work / "ready") / 2); });
    broken("the list is empty", [&] { fs::resize_file(work / "ready", 0); });
    broken("the new files are gone", [&] { fs::remove_all(work / "new"); });
    set_up(root);
    const std::string w = "update.tmp";
    const fs::path was = fs::current_path();
    fs::current_path(root);
    CHECK(run("seal " + w + " 2.11.0") == "sealed 2.11.0" && run("sealed " + w + " 2.10.0") == "sealed 2.11.0" && run("sealed " + w + " 3.0.0").rfind("error", 0) == 0, "the commands");
    fs::current_path(was);
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("rsupdate-" + std::to_string(std::hash<std::string>{}(std::to_string(reinterpret_cast<uintptr_t>(&g_passed)))));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    test_json();
    test_sha();
    test_newest();
    test_notes();
    test_verify(dir);
    test_install(dir);
    test_seal(dir);
    fs::remove_all(dir, ec);
    std::cout << "update tests: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}
