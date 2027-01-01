// RaymanRecomp.exe: builds the game from the player's disc with the ready-made parts in "kit", and starts it.
//   RaymanRecomp.exe                                    open the build window
//   RaymanRecomp.exe --prepare --game=<.cue> [--data <folder>] [--jobs N]
//   RaymanRecomp.exe --warm                             read the tools into memory; the build window does this when it opens
//   RaymanRecomp.exe --look <folder> --game=<.cue>     only make the menus' logo, cover and letters
//   RaymanRecomp.exe --play [--game=<.cue>] [--data <folder>] [--menu]   --menu: the game's own launcher comes first
// --prepare opens no window and prints "progress 0.4 Text" lines (docs of RecompLauncher, `prepare`).
#include "look.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace fs = std::filesystem;
using std::string; using std::wstring;

static const char *kBootSha256 = "36080c745f3d935000b8630952aa0a4e63fcdb53971887a638205a9fba805d66";      // SLUS-000.05 of Rayman (USA)
static HANDLE g_job;

static string utf8(const wstring &w) {
    string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), 0, 0); return s;
}
static wstring wide(const string &s) {
    wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size()); return w;
}
static void say(const string &line) {
    static std::mutex lock; std::lock_guard<std::mutex> hold(lock);
    const string out = line + "\n"; DWORD n;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, out.data(), (DWORD)out.size(), &n, 0);
}
static void progress(double at, const string &text) { char b[24]; snprintf(b, sizeof b, "progress %.3f ", at); say(b + text); }
struct Stop { int code; };
[[noreturn]] static void fail(const string &why) { say(why); throw Stop{1}; }
[[noreturn]] static void wrong(const string &why) { say("wrong-input game " + why); throw Stop{2}; }

static string slurp(const fs::path &p) { std::ifstream f(p, std::ios::binary); return string(std::istreambuf_iterator<char>(f), {}); }
static void spit(const fs::path &p, const string &s) {
    std::ofstream f(p, std::ios::binary); f.write(s.data(), (std::streamsize)s.size());
    if (!f) fail("Could not write " + utf8(p.wstring()) + ". Is the drive full?");
}

// Pipe ends are only handed to the program they are meant for: one more holder would keep the other end waiting.
struct Pipe {
    HANDLE read = 0, write = 0;
    Pipe() {
        SECURITY_ATTRIBUTES sa{sizeof sa, 0, TRUE};
        if (!CreatePipe(&read, &write, &sa, 1 << 20)) fail("Windows could not start the build. Close some programs and try again.");
    }
};

// Runs a program without a window and returns its exit code; what it printed goes to `output`.
static int run(const wstring &command, const fs::path &folder, string *output, HANDLE input = 0, std::vector<HANDLE> give = {}) {
    Pipe out; PROCESS_INFORMATION pi{}; STARTUPINFOEXW si{}; si.StartupInfo.cb = sizeof si;
    std::vector<HANDLE> mine = give; if (input) mine.push_back(input);
    give = mine; give.push_back(out.write);
    SIZE_T n = 0; InitializeProcThreadAttributeList(0, 1, 0, &n); std::vector<char> list(n);
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list.data();
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, give.data(), give.size() * sizeof(HANDLE), 0, 0);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES; si.StartupInfo.hStdInput = input; si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = out.write;
    wstring c = command;
    const BOOL ok = CreateProcessW(0, c.data(), 0, 0, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, 0, folder.c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(si.lpAttributeList); CloseHandle(out.write); for (HANDLE h : mine) CloseHandle(h);
    if (!ok) { CloseHandle(out.read); if (output) *output = "Could not start " + utf8(command.substr(0, 200)); return -1; }
    char b[4096]; DWORD k;
    while (ReadFile(out.read, b, sizeof b, &k, 0) && k) if (output && output->size() < 60000) output->append(b, k);
    CloseHandle(out.read); WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); return (int)code;
}

static string sha256(const string &data) {
    BCRYPT_ALG_HANDLE a = 0; BCRYPT_HASH_HANDLE h = 0; unsigned char d[32] = {}; string s;
    if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, 0, 0)) return s;
    if (!BCryptCreateHash(a, &h, 0, 0, 0, 0, 0)) { BCryptHashData(h, (PUCHAR)data.data(), (ULONG)data.size(), 0); BCryptFinishHash(h, d, 32, 0); BCryptDestroyHash(h); }
    BCryptCloseAlgorithmProvider(a, 0);
    for (unsigned char x : d) { char b[3]; snprintf(b, 3, "%02x", x); s += b; } return s;
}

// ---- The disc ----
static fs::path data_track(const fs::path &disc) {
    wstring e = disc.extension().wstring(); for (auto &c : e) c = (wchar_t)towlower(c);
    if (e == L".bin" || e == L".img") return disc;
    if (e != L".cue") wrong("Please choose the .cue file of your Rayman (USA) disc.");
    const string t = slurp(disc); size_t i = t.find("FILE");
    if (i == string::npos) wrong("That .cue file names no disc image.");
    size_t a = t.find('"', i), b = a == string::npos ? a : t.find('"', a + 1);
    if (b == string::npos) wrong("That .cue file could not be read.");
    const fs::path bin = disc.parent_path() / wide(t.substr(a + 1, b - a - 1));
    std::error_code ec; if (!fs::exists(bin, ec)) wrong("The .bin file that belongs to this .cue is not beside it.");
    return bin;
}
struct Disc {
    std::ifstream f; int size = 2048, skip = 0; bool quiet = false;
    explicit Disc(const fs::path &p) : f(p, std::ios::binary) {
        unsigned char h[16] = {}; f.read((char *)h, 16);
        static const unsigned char sync[12] = {0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0};
        if (!memcmp(h, sync, 12)) { size = 2352; skip = h[15] == 2 ? 24 : 16; }
    }
    string sectors(unsigned at, unsigned bytes) {
        string s;
        for (; s.size() < bytes; ++at) { char b[2048]; f.clear(); f.seekg((std::streamoff)at * size + skip); if (!f.read(b, 2048)) { if (quiet) return {}; wrong("The disc image is incomplete."); } s.append(b, 2048); }
        s.resize(bytes); return s;
    }
};
static unsigned le32(const string &s, size_t i) { return (unsigned char)s[i] | (unsigned char)s[i + 1] << 8 | (unsigned char)s[i + 2] << 16 | (unsigned)(unsigned char)s[i + 3] << 24; }
static string read_boot(const fs::path &disc) {
    Disc d(data_track(disc)); const string v = d.sectors(16, 2048);
    if (v.compare(1, 5, "CD001")) wrong("That is not a PlayStation disc image.");
    const string dir = d.sectors(le32(v, 158), std::min(le32(v, 166), 65536u));
    for (size_t i = 0; i + 33 < dir.size();) {
        const unsigned n = (unsigned char)dir[i]; if (!n) { i = (i / 2048 + 1) * 2048; continue; }
        const unsigned len = (unsigned char)dir[i + 32]; const string name = dir.substr(i + 33, len);
        if (name.rfind("SLUS-000.05", 0) == 0) {
            const string boot = d.sectors(le32(dir, i + 2), std::min(le32(dir, i + 10), 4u << 20));
            if (sha256(boot) != kBootSha256) wrong("This copy of Rayman has been changed. An unmodified USA disc is needed.");
            return boot;
        }
        i += n;
    }
    wrong("This is not the USA version of Rayman (SLUS-00005).");
}

// Any file of the disc by its path; empty when it is not there or cannot be read. Nothing is reported: only for extras.
static string read_file(const fs::path &disc, const string &path) {
    std::error_code ec; if (disc.empty() || !fs::exists(disc, ec)) return {};
    Disc d(data_track(disc)); d.quiet = true; const string v = d.sectors(16, 2048); if (v.size() < 2048) return {};
    unsigned at = le32(v, 158), bytes = std::min(le32(v, 166), 65536u);
    for (size_t from = 0;;) {
        const size_t slash = path.find('/', from); const string want = path.substr(from, slash - from), dir = d.sectors(at, bytes); bool found = false;
        for (size_t i = 0; i + 33 < dir.size();) {
            const unsigned n = (unsigned char)dir[i]; if (!n) { i = (i / 2048 + 1) * 2048; continue; }
            const string name = dir.substr(i + 33, (unsigned char)dir[i + 32]);
            if (name.substr(0, name.find(';')) == want) { at = le32(dir, i + 2); bytes = std::min(le32(dir, i + 10), 4u << 20); found = true; break; }
            i += n;
        }
        if (!found) return {};
        if (slash == string::npos) return d.sectors(at, bytes);
        from = slash + 1;
    }
}

// Reads files front to back, so that what uses them next finds them in memory. A program that loads by itself is read
// in small pieces all over the file, which takes a hard disk many times as long.
static void warm(const fs::path &folder, const wstring &kinds) {
    std::error_code ec; std::vector<char> b(4 << 20);
    for (auto &f : fs::directory_iterator(folder, ec)) {
        if (kinds.find(f.path().extension().wstring()) == wstring::npos || f.path().extension().empty()) continue;
        HANDLE h = CreateFileW(f.path().c_str(), GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, 0);
        if (h == INVALID_HANDLE_VALUE) continue;
        DWORD n; while (ReadFile(h, b.data(), (DWORD)b.size(), &n, 0) && n) {} CloseHandle(h);
    }
}

static bool look(const fs::path &disc, const fs::path &assets) {
    try { return make_look([&](const char *p) { return read_file(disc, p); }, assets); } catch (...) { return false; }
}

// ---- Settings ----
// RecompLauncher edits plain key files. The game keeps the choices of its own view in mods/state.toml, which has tables
// of a kind the launcher cannot reach, so they are passed on through options.ini, both ways: what changed since the last
// start wins, and what is changed in the game shows up in the launcher.
struct Option { const char *ini, *state, *standard; std::vector<const char *> values; };
static const Option kOptions[] = {
    {"widescreen", "aspect", "adaptive", {"adaptive", "16:9", "21:9", "4:3"}},
    {"smooth_motion", "frame-rate", "display", {"display", "120", "144", "165", "240", "off"}},
    {"disc_speed", "disc-speed", "fast", {"fast", "original"}},
};
static string trim(string s) {
    const auto space = [](char c) { return (unsigned char)c <= ' '; };
    while (!s.empty() && space(s.back())) s.pop_back();
    size_t i = 0; while (i < s.size() && space(s[i])) ++i;
    return s.substr(i);
}
// The value of `key` in a file of "key = value" lines, and where it stands. Quotes are left out.
static string find_value(const string &text, const string &key, size_t *at = nullptr, size_t *length = nullptr) {
    for (size_t i = 0; i < text.size();) {
        size_t e = text.find('\n', i); if (e == string::npos) e = text.size();
        const size_t q = text.find('=', i);
        if (q < e && trim(text.substr(i, q - i)) == key) {
            const string v = trim(text.substr(q + 1, e - q - 1)); const size_t p = v.empty() ? q + 1 : text.find(v, q + 1);
            if (at) *at = p;
            if (length) *length = v.size();
            return v.size() > 1 && v.front() == '"' && v.back() == '"' ? v.substr(1, v.size() - 2) : v;
        }
        i = e + 1;
    }
    return {};
}
static void set_value(string &text, const string &key, const string &value, bool quoted) {
    size_t at = string::npos, n = 0; find_value(text, key, &at, &n); const string v = quoted ? "\"" + value + "\"" : value;
    if (at != string::npos) { text.replace(at, n, n ? v : " " + v); return; }
    if (!text.empty() && text.back() != '\n') text += '\n';
    text += key + " = " + v + "\n";
}
// Keys have many spellings. The game wants SDL's ("Left Shift", "Return"); a name it does not know would be a dead key.
static string key_name(const string &given) {
    static const char *const kNames[][8] = {
        {"Return", "enter"}, {"Escape", "esc"}, {"Space", "spacebar"}, {"Backspace"}, {"Tab"}, {"None", "unbound"},
        {"Up", "arrowup", "uparrow"}, {"Down", "arrowdown", "downarrow"}, {"Left", "arrowleft", "leftarrow"}, {"Right", "arrowright", "rightarrow"},
        {"Left Shift", "shiftleft", "lshift", "shift"}, {"Right Shift", "shiftright", "rshift"},
        {"Left Ctrl", "ctrlleft", "lctrl", "leftcontrol", "controlleft", "lcontrol", "ctrl"}, {"Right Ctrl", "ctrlright", "rctrl", "rightcontrol", "controlright", "rcontrol"},
        {"Left Alt", "altleft", "lalt", "alt"}, {"Right Alt", "altright", "ralt", "altgr"},
        {"Insert", "ins"}, {"Delete", "del"}, {"Home"}, {"End"}, {"PageUp", "pgup"}, {"PageDown", "pgdn", "pgdown"}, {"CapsLock"},
        {"Mouse1", "mouseleft", "leftmouse", "lmb", "leftclick"}, {"Mouse3", "mouseright", "rightmouse", "rmb", "rightclick"}, {"Mouse2", "mousemiddle", "middlemouse", "mmb", "middleclick"},
    };
    const auto plain = [](const string &a) { string r; for (char c : a) if (c != ' ' && c != '_' && c != '-') r += (char)tolower((unsigned char)c); return r; };
    string k = plain(given);
    if (k.size() == 4 && !k.compare(0, 3, "key")) k = k.substr(3);                 // KeyA
    if (k.size() == 6 && !k.compare(0, 5, "digit")) k = k.substr(5);               // Digit1
    if (k.size() == 1) return string(1, (char)toupper((unsigned char)k[0]));
    for (auto &row : kNames) for (const char *n : row) if (n && plain(n) == k) return row[0];
    return given;
}
static void tidy_keys(const fs::path &file) {
    const string was = slurp(file); string now; bool ours = false;
    for (size_t i = 0; i < was.size();) {
        size_t e = was.find('\n', i); e = e == string::npos ? was.size() : e + 1; string line = was.substr(i, e - i); i = e; const string l = trim(line);
        if (!l.empty() && l[0] == '[') ours = l == "[player1]";
        const size_t q = line.find('=');
        if (ours && q != string::npos && !l.empty() && l[0] != '#' && l[0] != ';') {
            string keys, rest = trim(line.substr(q + 1)); bool changed = false;
            for (size_t p = 0; p <= rest.size();) { size_t c = rest.find(',', p); if (c == string::npos) c = rest.size(); const string one = trim(rest.substr(p, c - p)), k = key_name(one); changed |= one != k; if (!k.empty()) keys += (keys.empty() ? "" : ", ") + k; p = c + 1; }
            if (changed) line = line.substr(0, q + 1) + " " + keys + (line.find('\r') != string::npos ? "\r\n" : "\n");
        }
        now += line;
    }
    if (now != was) spit(file, now);
}
// The files RecompLauncher shows its settings from, before the game has run for the first time.
static void first_files(const fs::path &game) {
    std::error_code ec;
    if (!fs::exists(game / L"keybinds.ini", ec))
        spit(game / L"keybinds.ini", "# SDL key names. A second key may follow after a comma. Whatever is missing keeps its standard key.\n[player1]\nup = Up\ndown = Down\nleft = Left\nright = Right\ncross = X\ncircle = S\nsquare = Z\ntriangle = A\nl1 = Q\nr1 = W\nl2 = E\nr2 = R\nl3 = T\nr3 = Y\nstart = Return\nselect = Right Shift\n");
}
static void sync_options(const fs::path &game) {
    const fs::path ini = game / L"options.ini", seen = game / L"options-seen.txt", state = game / L"mods" / L"state.toml";
    string a = slurp(ini), b = slurp(state), last = slurp(seen); const string a0 = a, b0 = b, last0 = last;
    if (b.empty()) b = "format_version = 2\n\n[[package]]\nid = \"rayman.enhancement.view\"\n\n[[feature]]\npackage_id = \"rayman.enhancement.view\"\nid = \"view\"\nenabled = true\n[feature.values]\naspect = \"adaptive\"\n";
    if (find_value(b, "aspect").empty()) return;            // not the file this was written for: leave it alone
    if (a.empty()) a = "[game]\n";
    for (const Option &o : kOptions) {
        const string wanted = find_value(a, o.ini); string now = find_value(b, o.state); if (now.empty()) now = o.standard;
        const bool known = std::any_of(o.values.begin(), o.values.end(), [&](const char *v) { return wanted == v; });
        if (known && wanted != find_value(last, o.ini) && wanted != now) {
            now = wanted; size_t at = string::npos; find_value(b, o.state, &at);
            if (at != string::npos) set_value(b, o.state, now, true);
            else { find_value(b, "aspect", &at); b.insert(b.rfind('\n', at) + 1, string(o.state) + " = \"" + now + "\"\n"); }
        }
        set_value(a, o.ini, now, false); set_value(last, o.ini, now, false);
    }
    if (b != b0) spit(state, b);
    if (a != a0) spit(ini, a);
    if (last != last0) spit(seen, last);
}

// ---- Building ----
static void remove_tree(const fs::path &p) { std::error_code ec; fs::remove_all(p, ec); }
static int prepare(const fs::path &base, const fs::path &data, const fs::path &disc, int jobs) {
    const fs::path kit = base / L"kit", game = data / L"game", work = data / L"build", keep = data / L"build-input", stamp = game / L"build-version.txt";
    const string version = slurp(kit / L"version.txt"); std::error_code ec;
    if (version.empty()) fail("The kit folder is missing. Unpack the whole download and try again.");
    const bool built = slurp(stamp) == version && fs::exists(game / L"Rayman.exe", ec);
    if (built) {
        if (!disc.empty()) spit(game / L"disc.cfg", utf8(fs::absolute(disc).generic_wstring()) + "\n");
        progress(1, "Already built"); return 0;
    }
    std::thread tools([&] { warm(kit / L"bin", L".dll.exe"); }); struct Join { std::thread &t; ~Join() { if (t.joinable()) t.join(); } } joined{tools};
    progress(0, "Reading your disc"); remove_tree(work); fs::remove(stamp, ec);
    const string boot = disc.empty() ? slurp(keep / L"SLUS-000.05") : read_boot(disc);
    if (disc.empty() && sha256(boot) != kBootSha256) wrong("Please choose your disc again.");
    fs::create_directories(work / L"disc", ec); fs::create_directories(work / L"seeds", ec); fs::create_directories(game, ec); fs::create_directories(keep, ec);
    spit(keep / L"SLUS-000.05", boot); spit(work / L"disc" / L"SLUS-000.05", boot);
    spit(work / L"game.toml", slurp(kit / L"game.toml")); spit(work / L"seeds" / L"ghidra_funcs.txt", slurp(kit / L"ghidra_funcs.txt"));

    // The converter hands the game to the compilers directly, in a few pieces. The first piece has the functions the
    // game spends its time in (hot.txt) and is optimised; the others make no difference to the speed. A small PC works
    // on fewer pieces at a time: each takes a processor core and about 200 MB.
    progress(0.03, "Building the game");
    const int cores = std::max(1u, std::thread::hardware_concurrency()), pieces = 1 + std::clamp(cores, 4, 16);
    if (jobs < 1) jobs = cores + (cores > 2);
    MEMORYSTATUSEX mem{sizeof mem};
    if (GlobalMemoryStatusEx(&mem)) jobs = std::min(jobs, std::max(1, (int)(((long long)(mem.ullAvailPhys >> 20) - 250) / 200)));
    std::vector<Pipe> pipes(pieces); std::vector<HANDLE> ends; wstring units;
    for (auto &p : pipes) { ends.push_back(p.write); units += (units.empty() ? L"" : L",") + std::to_wstring((unsigned long long)(uintptr_t)p.write); }
    SetEnvironmentVariableW(L"PSXRECOMP_UNITS", units.c_str()); SetEnvironmentVariableW(L"PSXRECOMP_NO_PGXP_VARIANTS", L"1");
    SetEnvironmentVariableW(L"PSXRECOMP_HOT", (kit / L"hot.txt").c_str());
    std::vector<fs::path> objects(pieces); for (int i = 0; i < pieces; ++i) objects[i] = work / (L"game" + std::to_wstring(i) + L".o");
    string out, reason; int converted = 1; std::atomic<int> next{0}, done{0}; std::mutex lock; std::vector<std::thread> pool;
    pool.emplace_back([&] { converted = run(L"\"" + (kit / L"bin/psxrecomp-game.exe").wstring() + L"\" --config \"" + (work / L"game.toml").wstring() + L"\" --project-root \"" + kit.wstring() + L"\"", work, &out, 0, ends); });
    tools.join(); progress(0.2, "Building the game");
    for (int j = 0; j < std::min(jobs, pieces); ++j) pool.emplace_back([&] {
        for (int i; (i = next++) < pieces;) {
            // Paths inside the kit are relative, so the compiler starts there.
            string text; const int code = run(L"\"" + (kit / L"bin/clang-22.exe").wstring() + L"\" @compile.rsp " + (i ? L"-O0" : L"-O2") + L" -x c -c - -o \"" + objects[i].wstring() + L"\"", kit, &text, pipes[i].read);
            std::lock_guard<std::mutex> hold(lock); if (code && reason.empty()) reason = text.empty() ? "The compiler stopped with code " + std::to_string(code) + "." : text.substr(0, 1500);
            progress(0.25 + 0.65 * ++done / pieces, "Building the game");
        }
    });
    const fs::path fresh = game / L"Rayman.new.exe"; string files;
    pool.emplace_back([&] {                     // meanwhile, the game's other files and what the last step reads
        warm(kit / L"lib", L".a"); std::error_code e;
        for (auto &f : fs::recursive_directory_iterator(kit / L"game", e)) {      // the player's own files are not in there
            const fs::path to = game / fs::relative(f.path(), kit / L"game"); std::error_code x;
            if (f.is_directory()) fs::create_directories(to, x); else { fs::copy_file(f.path(), to, fs::copy_options::overwrite_existing, x); if (x && files.empty()) files = utf8(to.wstring()); }
        }
        fs::create_directories(game / L"saves", e); fs::remove(fresh, e);
        // The look of the menus comes from the player's disc. They work without it.
        fs::path from = disc; if (from.empty()) { string s = slurp(game / L"disc.cfg"); while (!s.empty() && (unsigned char)s.back() <= ' ') s.pop_back(); from = wide(s); }
        look(from, game / L"assets");
    });
    for (auto &t : pool) t.join();
    if ((!reason.empty() || converted) && jobs > 1) {       // most likely out of memory: once more, one piece at a time
        say("Trying again with less memory."); return prepare(base, data, disc, 1);
    }
    if (!reason.empty()) fail("The game could not be built.\n" + reason);
    if (converted) fail("The game could not be converted.\n" + out.substr(out.size() > 1500 ? out.size() - 1500 : 0));

    progress(0.95, "Putting it together");
    string list; for (auto &o : objects) list += "\"" + utf8(o.generic_wstring()) + "\"\n"; spit(work / L"objects.rsp", list);
    string link = slurp(kit / L"link.rsp"); const string mark = "@OBJECTS"; const size_t at = link.find(mark);
    if (at == string::npos) fail("The kit is damaged. Unpack the download again.");
    link.replace(at, mark.size(), list); spit(work / L"link.rsp", link); out.clear();
    if (run(L"\"" + (kit / L"bin/ld.lld.exe").wstring() + L"\" -o \"" + fresh.wstring() + L"\" \"@" + (work / L"link.rsp").wstring() + L"\"", kit, &out)) fail("The game could not be put together.\n" + out.substr(0, 1500));

    // Written once, next to its final name, and renamed: a second copy would cost a slow drive as long as the build.
    if (!files.empty()) fail("Could not write " + files);
    if (!MoveFileExW(fresh.c_str(), (game / L"Rayman.exe").c_str(), MOVEFILE_REPLACE_EXISTING)) fail("Could not write Rayman.exe. Close the game and try again.");
    if (!disc.empty()) spit(game / L"disc.cfg", utf8(fs::absolute(disc).generic_wstring()) + "\n");
    if (GetEnvironmentVariableW(L"RAYMAN_TIMES", 0, 0)) {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION u{}; QueryInformationJobObject(g_job, JobObjectBasicAccountingInformation, &u, sizeof u, 0);
        say("processor time " + std::to_string((u.TotalUserTime.QuadPart + u.TotalKernelTime.QuadPart) / 10000000.0) + " s, " + std::to_string(jobs) + " at a time");
    }
    first_files(game); sync_options(game);
    remove_tree(work); spit(stamp, version); progress(1, "Done"); return 0;
}

// ---- Playing ----
static int play(const fs::path &data, const fs::path &disc, bool menu) {
    const fs::path game = data / L"game", home = data / L"local"; std::error_code ec; fs::create_directories(home, ec);
    // Everything the game writes stays in this folder.
    SetEnvironmentVariableW(L"LOCALAPPDATA", home.c_str()); SetEnvironmentVariableW(L"APPDATA", home.c_str());
    // The engine would move its saves and settings out of the game's folder for this; recomplauncher.json names that folder.
    SetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", 0); SetEnvironmentVariableW(L"RECOMP_DATA_DIR", 0);
    if (fs::exists(game / L"Rayman.exe", ec)) { first_files(game); sync_options(game); tidy_keys(game / L"keybinds.ini"); }
    wstring c = L"\"" + (game / L"Rayman.exe").wstring() + L"\"";
    if (!disc.empty() && menu) c += L" --disc \"" + disc.wstring() + L"\"";
    else if (!disc.empty()) {                        // straight into the game
        c += L" --no-launcher --disc \"" + disc.wstring() + L"\"";
    }
    STARTUPINFOW si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(0, c.data(), 0, 0, FALSE, 0, 0, game.c_str(), &si, &pi)) { say("The game has not been built yet."); return 20; }
    WaitForSingleObject(pi.hProcess, INFINITE); DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code); sync_options(game); return (int)code;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int n = 0; wchar_t **a = CommandLineToArgvW(GetCommandLineW(), &n);
    wchar_t self[32768]; GetModuleFileNameW(0, self, 32768); const fs::path base = fs::path(self).parent_path();
    fs::path data, disc, picture; bool make = false, go = false, menu = false, args_warm = false; int jobs = 0;
    wchar_t env[32768]; if (const DWORD k = GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", env, 32768); k && k < 32768) data = env;
    for (int i = 1; i < n; ++i) {
        const wstring x = a[i]; auto value = [&](const wchar_t *name, wstring &to) {
            const wstring k = name; if (x == k && i + 1 < n) { to = a[++i]; return true; } if (x.rfind(k + L"=", 0) == 0) { to = x.substr(k.size() + 1); return true; } return false; };
        wstring v;
        if (x == L"--prepare") make = true; else if (x == L"--warm") args_warm = true; else if (x == L"--play") go = true; else if (x == L"--menu") menu = true;
        else if (value(L"--look", v)) picture = v; else if (value(L"--game", v)) disc = v; else if (value(L"--data", v)) data = v; else if (value(L"--jobs", v)) jobs = _wtoi(v.c_str());
    }
    if (data.empty()) data = base; else data = fs::absolute(data);
    if (!disc.empty()) disc = fs::absolute(disc);
    if (!picture.empty()) return look(disc, picture) ? 0 : 1;
    if (args_warm) { warm(base / L"kit/bin", L".dll.exe"); warm(base / L"kit/lib", L".a"); return 0; }
    if (make) {                                 // when this ends, however it ends, so does everything it started
        g_job = CreateJobObjectW(0, 0); JOBOBJECT_EXTENDED_LIMIT_INFORMATION l{}; l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &l, sizeof l); AssignProcessToJobObject(g_job, GetCurrentProcess());
        try { return prepare(base, data, disc, jobs); } catch (const Stop &s) { return s.code; } catch (const std::exception &e) { say(e.what()); return 1; }
    }
    if (go) return play(data, disc, menu);
    const wstring c = L"-NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File \"" + (base / L"launcher.ps1").wstring() + L"\"";
    return (INT_PTR)ShellExecuteW(0, L"open", L"powershell.exe", c.c_str(), base.c_str(), SW_HIDE) > 32 ? 0 : 1;
}
