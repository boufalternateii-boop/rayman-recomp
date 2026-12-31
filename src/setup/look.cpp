#include "look.h"
#include "letters.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <vector>
namespace fs = std::filesystem;
using std::string; using std::vector;

// ---- Pictures ----
struct Image { int w = 0, h = 0; vector<float> c[4]; Image(int w, int h) : w(w), h(h) { for (auto &x : c) x.assign((size_t)w * h, 0); } };

static vector<float> blur(const vector<float> &s, int w, int h, float sigma) {
    const int r = (int)std::ceil(sigma * 3); vector<float> k(2 * r + 1), m(s.size()), o(s.size()); float sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[i + r] = std::exp(-i * i / (2 * sigma * sigma));
    for (auto &x : k) x /= sum;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { float v = 0; for (int i = -r; i <= r; ++i) v += k[i + r] * s[(size_t)y * w + std::clamp(x + i, 0, w - 1)]; m[(size_t)y * w + x] = v; }
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { float v = 0; for (int i = -r; i <= r; ++i) v += k[i + r] * m[(size_t)std::clamp(y + i, 0, h - 1) * w + x]; o[(size_t)y * w + x] = v; }
    return o;
}
static vector<float> enlarge(const vector<float> &s, int w, int h, int z) {
    vector<float> o((size_t)w * z * h * z);
    for (int y = 0; y < h * z; ++y) for (int x = 0; x < w * z; ++x) o[(size_t)y * w * z + x] = s[(size_t)(y / z) * w + x / z];
    return o;
}
static Image screen(const string &raw) {        // 320x240, 15 bits a pixel
    Image m(320, 240);
    for (int i = 0; i < 320 * 240; ++i) {
        const unsigned p = (unsigned char)raw[i * 2] | (unsigned char)raw[i * 2 + 1] << 8;
        for (int c = 0; c < 3; ++c) m.c[c][i] = (float)((p >> (5 * c) & 31) * 255 / 31);
    }
    return m;
}
static void write_file(const fs::path &p, const string &s) {
    std::error_code ec; fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary); f.write(s.data(), (std::streamsize)s.size());
}
static void write_tga(const fs::path &p, const Image &m) {
    string s("\0\0\2\0\0\0\0\0\0\0\0\0", 12); const auto byte = [&](float v) { s += (char)(unsigned char)std::clamp(v, 0.f, 255.f); };
    for (int v : {m.w, m.h}) { s += (char)(v & 255); s += (char)(v >> 8); }
    s += (char)32; s += (char)0x28;
    for (size_t i = 0; i < (size_t)m.w * m.h; ++i) { byte(m.c[2][i]); byte(m.c[1][i]); byte(m.c[0][i]); byte(m.c[3][i]); }
    write_file(p, s);
}

static float at(const Image &m, int c, float x, float y) {      // bilinear
    x = std::clamp(x, 0.f, m.w - 1.001f); y = std::clamp(y, 0.f, m.h - 1.001f); const int i = (int)x, j = (int)y; const float u = x - i, v = y - j; const auto &p = m.c[c];
    const size_t q = (size_t)j * m.w + i; return (p[q] * (1 - u) + p[q + 1] * u) * (1 - v) + (p[q + m.w] * (1 - u) + p[q + m.w + 1] * u) * v;
}
// The logo's faces are the only gold on the title screen. They are cut out, smoothed to four times the size and get a
// purple side and a dark edge, like on the box.
static Image logo_of(const Image &title) {
    const int w = 320, top = 45, h = 140, Z = 4, W = w * Z, H = h * Z, P = 90; vector<char> gold((size_t)w * h), seen(gold.size()); vector<vector<int>> parts; size_t big = 0;
    vector<float> m(gold.size()), k[3]; for (auto &x : k) x.resize(m.size());
    for (int i = 0; i < w * h; ++i) { const float r = title.c[0][i + top * w], g = title.c[1][i + top * w], b = title.c[2][i + top * w]; gold[i] = g > b + 6 && r >= g && r > 100 && r - b > 14; }
    for (int i = 0; i < w * h; ++i) if (gold[i] && !seen[i]) {
        vector<int> st{i}, part; seen[i] = 1;
        while (!st.empty()) { const int p = st.back(), x = p % w, y = p / w; st.pop_back(); part.push_back(p); for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) { const int X = x + dx, Y = y + dy, q = Y * w + X; if (X >= 0 && Y >= 0 && X < w && Y < h && gold[q] && !seen[q]) { seen[q] = 1; st.push_back(q); } } }
        big = std::max(big, part.size()); parts.push_back(part);
    }
    if (big < 400) return Image(0, 0);
    for (auto &part : parts) if (part.size() > big / 8) for (int p : part) { m[p] = 1; for (int c = 0; c < 3; ++c) k[c][p] = title.c[c][p + top * w]; }
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) { const int p = y * w + x; const float n = m[p - 1] + m[p + 1] + m[p - w] + m[p + w]; if (m[p] == 0 && n >= 3) { m[p] = 1; for (int c = 0; c < 3; ++c) k[c][p] = (k[c][p - 1] + k[c][p + 1] + k[c][p - w] + k[c][p + w]) / n; } }
    const auto edge = blur(enlarge(m, w, h, Z), W, H, Z * .62f), weight = blur(enlarge(m, w, h, Z), W, H, Z * .8f);
    Image face(W, H), o(W + 2 * P, H);
    for (int c = 0; c < 3; ++c) { static const float gain[3] = {1.06f, 1.05f, .9f}; const auto f = blur(enlarge(k[c], w, h, Z), W, H, Z * .8f); for (size_t i = 0; i < f.size(); ++i) face.c[c][i] = f[i] / std::max(.05f, weight[i]) * gain[c] + (c ? 0 : 4); }
    for (size_t i = 0; i < edge.size(); ++i) face.c[3][i] = std::clamp((edge[i] - .5f) * Z * .9f + .5f, 0.f, 1.f);
    const auto grown = [&](float by) { Image g(W, H); for (int d = 0; d < 8; ++d) { const float a = d * 3.14159265f / 4, ox = by * std::cos(a), oy = by * std::sin(a); for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) { auto &v = g.c[3][(size_t)y * W + x]; v = std::max(v, at(face, 3, x + ox, y + oy)); } } return g; };
    const auto lay = [&](const Image &s, float wide, float down, std::array<float, 3> col, bool own) {
        for (int y = 0; y < H; ++y) for (int x = 0; x < o.w; ++x) {
            const float X = (x - o.w / 2.f) / wide + W / 2.f, Y = y - down; if (X < 0 || Y < 0 || X > W - 1 || Y > H - 1) continue;
            const float a = at(s, 3, X, Y); if (a <= 0) continue; const size_t i = (size_t)y * o.w + x; const float under = o.c[3][i] * (1 - a), all = a + under;
            for (int c = 0; c < 3; ++c) o.c[c][i] = ((own ? at(s, c, X, Y) : col[c]) * a + o.c[c][i] * under) / all;
            o.c[3][i] = all;
        }
    };
    const int S = 26; const std::array<float, 3> ink{28, 6, 36}; const Image thick = grown(6), thin = grown(2.5f);
    for (int i = S; i >= 0; i -= 13) lay(thick, 1 + i * .0032f, i * .55f, ink, false);
    for (int i = S; i >= 1; i -= 2) { const float t = i / (float)S; lay(face, 1 + i * .0032f, i * .55f, {150 - 70 * t, 62 - 34 * t, 158 - 62 * t}, false); }
    lay(thin, 1, 0, ink, false); lay(face, 1, 0, ink, true);
    int x0 = o.w, x1 = 0, y0 = H, y1 = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < o.w; ++x) { float &a = o.c[3][(size_t)y * o.w + x]; a *= 255; if (a > 8) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); } }
    if (x1 - x0 < W / 2 || y1 - y0 < H / 4) return Image(0, 0);
    Image r(x1 - x0 + 1, y1 - y0 + 1);
    for (int c = 0; c < 4; ++c) for (int y = 0; y < r.h; ++y) for (int x = 0; x < r.w; ++x) r.c[c][(size_t)y * r.w + x] = o.c[c][(size_t)(y + y0) * o.w + x + x0];
    return r;
}
static Image cover_of(const Image &plain, const Image &logo) {
    const int S = 800; Image o(S, S); const float k = 240.f / S, lw = S * .94f, z = logo.w / lw, lh = logo.h / z, lx = (S - lw) / 2, ly = S * .5f - lh / 2;
    for (int y = 0; y < S; ++y) for (int x = 0; x < S; ++x) {
        const size_t i = (size_t)y * S + x; const float X = (x - lx) * z, Y = (y - ly) * z; const bool in = X >= 0 && Y >= 0 && X < logo.w - 1 && Y < logo.h - 1;
        const float a = in ? at(logo, 3, X, Y) / 255 : 0; o.c[3][i] = 255;
        for (int c = 0; c < 3; ++c) o.c[c][i] = at(plain, c, 40 + x * k, y * k) * (1 - a) + (in ? at(logo, c, X, Y) : 0) * a;
    }
    return o;
}

// ---- Letters ----
// Each big letter is traced along its outline and written as a TrueType font. Capitals serve as small letters too.
struct Point { double x, y; };
using Outline = vector<Point>;
struct Glyph { vector<Outline> lines; double advance = 0; };
static constexpr double kUnit = 24, kBase = 30; static constexpr int S = 4, P = 3;

static Glyph trace(const vector<vector<double>> &mask) {
    const int h = (int)mask.size(), w = (int)mask[0].size(), H = (h + 2 * P) * S + 1, W = (w + 2 * P) * S + 1; vector<vector<double>> f(H, vector<double>(W)); const double sg = .62, T = .50037;
    for (int i = 0; i < H; ++i) for (int j = 0; j < W; ++j) {
        const double cy = (double)i / S - P - .5, cx = (double)j / S - P - .5; double t = 0, n = 0;
        for (int y = (int)cy - 2; y < (int)cy + 4; ++y) for (int x = (int)cx - 2; x < (int)cx + 4; ++x) {
            const double v = std::exp(-((y - cy) * (y - cy) + (x - cx) * (x - cx)) / (2 * sg * sg)); n += v; if (y >= 0 && y < h && x >= 0 && x < w) t += v * mask[y][x];
        }
        f[i][j] = t / n;
    }
    using Cell = std::pair<int, int>; using Edge = std::pair<Cell, Cell>; std::map<Edge, Edge> next; std::map<Edge, Point> where;
    const auto cut = [&](Cell a, Cell b, double va, double vb) { if (b < a) { std::swap(a, b); std::swap(va, vb); } const double t = (T - va) / (vb - va); where[{a, b}] = {a.first + (b.first - a.first) * t, a.second + (b.second - a.second) * t}; return Edge{a, b}; };
    for (int y = 0; y + 1 < H; ++y) for (int x = 0; x + 1 < W; ++x) {
        const Cell p[4] = {{x, y}, {x + 1, y}, {x + 1, y + 1}, {x, y + 1}}; double v[4]; bool in[4]; int count = 0;
        for (int i = 0; i < 4; ++i) { v[i] = f[p[i].second][p[i].first]; in[i] = v[i] >= T; count += in[i]; }
        if (!count || count == 4) continue;
        vector<std::pair<Edge, bool>> ev;
        for (int i = 0; i < 4; ++i) { const int j = (i + 1) % 4; if (in[i] != in[j]) ev.push_back({cut(p[i], p[j], v[i], v[j]), in[i]}); }
        if (ev.size() == 2) { const int o = ev[0].second ? 0 : 1; next[ev[o].first] = ev[1 - o].first; }
        else { const int o = ev[0].second ? 0 : 1; for (int k = 0; k < 2; ++k) next[ev[(o + 2 * k) % 4].first] = ev[(o + 2 * k + 3) % 4].first; }
    }
    Glyph g;
    while (!next.empty()) {
        const Edge s = next.begin()->first; Outline c; Edge e = s;
        do { c.push_back(where[e]); const auto it = next.find(e); if (it == next.end()) { c.clear(); break; } const Edge n = it->second; next.erase(it); e = n; } while (e != s);
        if (c.size() > 8) g.lines.push_back(c);
    }
    const std::function<Outline(const Outline &)> thin = [&](const Outline &a) -> Outline {
        if (a.size() < 3) return a;
        const Point p = a.front(), q = a.back(); double L = std::hypot(q.x - p.x, q.y - p.y), most = -1; if (L == 0) L = 1e-9; size_t k = 0;
        for (size_t i = 0; i < a.size(); ++i) { const double d = std::fabs((q.x - p.x) * (p.y - a[i].y) - (p.x - a[i].x) * (q.y - p.y)) / L; if (d > most) { most = d; k = i; } }
        if (most <= .22) return {p, q};
        Outline l = thin(Outline(a.begin(), a.begin() + (long)k + 1)), r = thin(Outline(a.begin() + (long)k, a.end())); l.pop_back(); l.insert(l.end(), r.begin(), r.end()); return l;
    };
    double x0 = 1e9, x1 = -1e9;
    for (auto &c : g.lines) {
        size_t k = 0; double most = -1; for (size_t i = 0; i < c.size(); ++i) { const double d = std::pow(c[i].x - c[0].x, 2) + std::pow(c[i].y - c[0].y, 2); if (d > most) { most = d; k = i; } }
        Outline a = thin(Outline(c.begin(), c.begin() + (long)k + 1)), tail(c.begin() + (long)k, c.end()); tail.push_back(c[0]); Outline b = thin(tail); a.pop_back(); a.insert(a.end(), b.begin(), b.end()); a.pop_back(); c = a;
        for (auto &p : c) { p = {(p.x / S - P) * kUnit, (kBase - (p.y / S - P)) * kUnit}; x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); }
    }
    for (auto &c : g.lines) for (auto &p : c) p.x += 36 - x0;
    g.advance = x1 - x0 + 72; return g;
}
static void clean(vector<vector<double>> &m) {  // drop specks; close one-pixel holes in the shading
    const int h = (int)m.size(), w = (int)m[0].size(); vector<vector<int>> seen(h, vector<int>(w)); vector<vector<std::pair<int, int>>> parts; size_t big = 0;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) if (m[y][x] && !seen[y][x]) {
        vector<std::pair<int, int>> st{{x, y}}, c; seen[y][x] = 1;
        while (!st.empty()) { const auto p = st.back(); st.pop_back(); c.push_back(p); for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) { const int X = p.first + dx, Y = p.second + dy; if (X >= 0 && Y >= 0 && X < w && Y < h && m[Y][X] && !seen[Y][X]) { seen[Y][X] = 1; st.push_back({X, Y}); } } }
        big = std::max(big, c.size()); parts.push_back(c);
    }
    for (auto &c : parts) if ((double)c.size() < std::max(4.0, big * .06)) for (auto &p : c) m[p.second][p.first] = 0;
    for (int y = 1; y < h - 1; ++y) for (int x = 1; x < w - 1; ++x) if (!m[y][x] && (m[y][x + 1] != 0) + (m[y][x - 1] != 0) + (m[y + 1][x] != 0) + (m[y - 1][x] != 0) >= 3) m[y][x] = 1;
}

static void be(string &s, uint32_t v, int bytes) { for (int i = bytes - 1; i >= 0; --i) s += (char)(v >> (8 * i) & 255); }
static uint32_t checksum(string d) { d.resize((d.size() + 3) & ~(size_t)3); uint32_t s = 0; for (size_t i = 0; i < d.size(); i += 4) s += (uint32_t)(unsigned char)d[i] << 24 | (uint32_t)(unsigned char)d[i + 1] << 16 | (uint32_t)(unsigned char)d[i + 2] << 8 | (unsigned char)d[i + 3]; return s; }

static string font_of(std::map<char, Glyph> letters) {
    const auto range = [](const Glyph &g, bool top) { double v = top ? -1e9 : 1e9; for (auto &c : g.lines) for (auto &p : c) v = top ? std::max(v, p.y) : std::min(v, p.y); return v; };
    vector<double> caps, lows; for (char c : string("EHKT")) if (letters.count(c)) caps.push_back(range(letters[c], true)); for (char c : string("AHMT")) if (letters.count(c)) lows.push_back(range(letters[c], false));
    if (caps.empty() || lows.empty()) return {};
    std::sort(caps.begin(), caps.end()); std::sort(lows.begin(), lows.end()); const double shift = -lows[lows.size() / 2], K = 720 / (caps[caps.size() / 2] + shift);
    vector<Glyph> G(1); G[0].advance = 250; std::map<uint32_t, uint32_t> cmap{{32, 0}};
    const auto scale = [](Glyph g, double x, double y, double dy) { for (auto &c : g.lines) for (auto &p : c) p = {p.x * x, (p.y + dy) * y}; g.advance *= x; return g; };
    for (auto &[ch, raw] : letters) {
        Glyph g = scale(raw, K, K, shift);
        if (ch == '0') { const double t = range(g, true), l = range(g, false), q = 690 / (t - l); g = scale(g, std::min(q, 1.25), q, -l); }   // the game writes zero as a small ring
        cmap[(unsigned char)ch] = (uint32_t)G.size(); G.push_back(g);
        if (ch >= 'A' && ch <= 'Z') { cmap[(uint32_t)ch + 32] = (uint32_t)G.size(); G.push_back(scale(g, .8, .8, 0)); }
    }
    string glyf, loca, hmtx; int X0 = 9999, Y0 = 9999, X1 = -9999, Y1 = -9999; size_t points = 0, lines = 0; uint32_t widest = 0; be(loca, 0, 4);
    for (auto &g : G) {
        vector<vector<std::pair<int, int>>> cs; int x0 = 9999, y0 = 9999, x1 = -9999, y1 = -9999; size_t n = 0;
        for (auto &c : g.lines) { vector<std::pair<int, int>> o; for (auto &p : c) { const std::pair<int, int> q{(int)std::lround(p.x), (int)std::lround(p.y)}; if (o.empty() || o.back() != q) o.push_back(q); } while (o.size() > 1 && o.back() == o.front()) o.pop_back(); if (o.size() < 3) continue; for (auto &q : o) { x0 = std::min(x0, q.first); x1 = std::max(x1, q.first); y0 = std::min(y0, q.second); y1 = std::max(y1, q.second); } n += o.size(); cs.push_back(o); }
        if (!cs.empty()) {
            be(glyf, (uint32_t)cs.size(), 2); for (int v : {x0, y0, x1, y1}) be(glyf, (uint32_t)v, 2);
            int e = -1; for (auto &c : cs) be(glyf, (uint32_t)(e += (int)c.size()), 2);
            be(glyf, 0, 2); glyf += string(n, '\1'); int at = 0; for (auto &c : cs) for (auto &q : c) { be(glyf, (uint32_t)(q.first - at), 2); at = q.first; } at = 0; for (auto &c : cs) for (auto &q : c) { be(glyf, (uint32_t)(q.second - at), 2); at = q.second; }
            while (glyf.size() & 3) glyf += '\0';
            X0 = std::min(X0, x0); Y0 = std::min(Y0, y0); X1 = std::max(X1, x1); Y1 = std::max(Y1, y1); points = std::max(points, n); lines = std::max(lines, cs.size());
        } else x0 = 0;
        be(loca, (uint32_t)glyf.size(), 4); const uint32_t a = (uint32_t)std::lround(g.advance); widest = std::max(widest, a); be(hmtx, a, 2); be(hmtx, (uint32_t)x0, 2);
    }
    const auto pack = [](std::initializer_list<std::pair<long, int>> v) { string s; for (auto &x : v) be(s, (uint32_t)x.first, x.second); return s; };
    const uint32_t n = (uint32_t)G.size(), sc = (uint32_t)cmap.size() + 1; uint32_t e = 0; while (2u << e <= sc) ++e; const long asc = 865, dsc = -235;
    string cm = pack({{0, 2}, {1, 2}, {3, 2}, {1, 2}, {12, 4}, {4, 2}, {16 + 8 * (long)sc, 2}, {0, 2}, {(long)sc * 2, 2}, {2l << e, 2}, {(long)e, 2}, {(long)sc * 2 - (2l << e), 2}}), a, b, d;
    for (auto &[c, g] : cmap) { be(a, c, 2); be(b, c, 2); be(d, g - c, 2); } be(a, 0xFFFF, 2); be(b, 0xFFFF, 2); be(d, 1, 2); cm += a + string(2, '\0') + b + d + string(sc * 2, '\0');
    string st, rec; uint32_t at = 0; const std::pair<int, const char *> names[] = {{1, "Rayman Letters"}, {2, "Regular"}, {4, "Rayman Letters"}, {6, "RaymanLetters"}};
    for (auto &[id, s] : names) { const uint32_t L = (uint32_t)std::strlen(s) * 2; rec += pack({{3, 2}, {1, 2}, {0x409, 2}, {id, 2}, {(long)L, 2}, {(long)at, 2}}); at += L; for (const char *q = s; *q; ++q) { st += '\0'; st += *q; } }
    std::map<string, string> T;
    T["cmap"] = cm; T["glyf"] = glyf; T["loca"] = loca; T["hmtx"] = hmtx; T["name"] = pack({{0, 2}, {4, 2}, {54, 2}}) + rec + st; T["post"] = pack({{0x30000, 4}, {0, 4}, {-100, 2}, {50, 2}, {0, 4}, {0, 4}, {0, 4}, {0, 4}, {0, 4}});
    T["head"] = pack({{0x10000, 4}, {0x10000, 4}, {0, 4}, {0x5F0F3CF5, 4}, {3, 2}, {1000, 2}, {0, 4}, {0, 4}, {0, 4}, {0, 4}, {X0, 2}, {Y0, 2}, {X1, 2}, {Y1, 2}, {0, 2}, {8, 2}, {2, 2}, {1, 2}, {0, 2}});
    T["hhea"] = pack({{0x10000, 4}, {asc, 2}, {dsc, 2}, {0, 2}, {(long)widest, 2}, {0, 2}, {0, 2}, {X1, 2}, {1, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {(long)n, 2}});
    T["maxp"] = pack({{0x10000, 4}, {(long)n, 2}, {(long)points, 2}, {(long)lines, 2}, {0, 2}, {0, 2}, {1, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}, {0, 2}});
    T["OS/2"] = pack({{3, 2}, {500, 2}, {700, 2}, {5, 2}, {0, 2}, {650, 2}, {600, 2}, {0, 2}, {75, 2}, {650, 2}, {600, 2}, {0, 2}, {350, 2}, {50, 2}, {250, 2}, {0, 2}}) + string(10, '\0') + pack({{1, 4}, {0, 4}, {0, 4}, {0, 4}}) + "NONE" + pack({{0x40, 2}, {32, 2}, {(long)cmap.rbegin()->first, 2}, {asc, 2}, {dsc, 2}, {0, 2}, {asc, 2}, {-dsc, 2}, {1, 4}, {0, 4}, {500, 2}, {720, 2}, {0, 2}, {32, 2}, {0, 2}});
    const uint32_t t = (uint32_t)T.size(); uint32_t k = 0; while (2u << k <= t) ++k; string head = pack({{0x10000, 4}, {(long)t, 2}, {16l << k, 2}, {(long)k, 2}, {16l * t - (16l << k), 2}}), body; const size_t off = 12 + 16 * t;
    for (auto &[tag, data] : T) { head += tag; be(head, checksum(data), 4); be(head, (uint32_t)(off + body.size()), 4); be(head, (uint32_t)data.size(), 4); body += data; while (body.size() & 3) body += '\0'; }
    string font = head + body; const size_t h = font.find("head") + 8; const uint32_t where = (uint32_t)(unsigned char)font[h] << 24 | (uint32_t)(unsigned char)font[h + 1] << 16 | (uint32_t)(unsigned char)font[h + 2] << 8 | (unsigned char)font[h + 3];
    string fix; be(fix, 0xB1B0AFBAu - checksum(font), 4); font.replace(where + 8, 4, fix); return font;
}

static string letters_font(const string &sheet) {
    std::map<char, Glyph> letters;
    for (const Letter &l : kLetters) {
        vector<vector<double>> m(l.h, vector<double>(l.w)); size_t on = 0;
        for (int y = 0; y < l.h; ++y) for (int x = 0; x < l.w; ++x) {
            const size_t at = l.at + (size_t)y * kLetterStride + x; if (at / 2 >= sheet.size()) return {};
            const unsigned v = (unsigned char)sheet[at / 2] >> (at & 1 ? 4 : 0) & 15; if (v && !(kLetterSide >> v & 1)) { m[y][x] = 1; ++on; }
        }
        if (on < 6) return {};
        clean(m); letters[l.ch] = trace(m);
    }
    return font_of(letters);
}

bool make_look(const std::function<string(const char *)> &read, const fs::path &assets) {
    const string plain = read("RAY/IMA/VIG/FND01.R16"), title = read("RAY/IMA/VIG/FND02.R16"), sheet = read(kLetterFile);
    if (plain.size() < 153600 || title.size() < 153600) return false;
    const Image p = screen(plain), logo = logo_of(screen(title)); if (!logo.w) return false;
    const string font = letters_font(sheet); if (font.empty()) return false;
    write_tga(assets / "img" / "brand_game.tga", logo); write_tga(assets / "img" / "boxart.tga", cover_of(p, logo)); write_file(assets / "fonts" / "heading_game.ttf", font);
    return true;
}
