/* Text on Linux: fontconfig finds the fonts, Cairo draws the letters into a
   mask, and the mask is blended into the back buffer. Sizes, line heights and
   wrapping follow what Windows does, so a layout made there fits here.
   Included by engine_linux_2d.inl. */

struct LxGlyph { int face = 0; unsigned long index = 0; int adv = 0; };

#ifdef __EMSCRIPTEN__
static const char* lx_stand_in(const std::string& face, double& fixed);
#include "text_web.inl"
#else
#include FT_TRUETYPE_TABLES_H

struct LxFace { FcPattern* pat = nullptr; cairo_scaled_font_t* font = nullptr; };
struct LxFont {
    int id = 0;
    int size = 14;
    bool italic = false;
    double squeeze = 1;              /* a stand-in made as wide as the font asked for */
    int ascent = 0, descent = 0;
    FcFontSet* set = nullptr;        /* every font that may help, best first */
    std::vector<LxFace> faces;       /* the same, opened when first needed */
    std::unordered_map<uint32_t, LxGlyph> glyphs;
};
static std::unordered_map<std::string, LxFont*> g_lxFonts;
static int g_lxFontIds = 0;
#endif

/* The words of one call as a picture: how opaque each pixel is. */
struct LxWords {
    int w = 0, h = 0;                /* as laid out */
    int ox = 0, oy = 0;              /* where the mask starts, from the layout's corner */
    int mw = 0, mh = 0, stride = 0;
    std::vector<uint8_t> a;
};
static std::unordered_map<std::string, LxWords> g_lxWords;
static size_t g_lxWordsBytes = 0;

static void text_cache_clear() { g_lxWords.clear(); g_lxWordsBytes = 0; }
static void release_fonts() {}

#ifndef __EMSCRIPTEN__
static void lx_fonts_clear() {
    text_cache_clear();
    for (auto& kv : g_lxFonts) {
        for (LxFace& f : kv.second->faces) {
            if (f.font) cairo_scaled_font_destroy(f.font);
            if (f.pat) FcPatternDestroy(f.pat);
        }
        if (kv.second->set) FcFontSetDestroy(kv.second->set);
        delete kv.second;
    }
    g_lxFonts.clear();
}

/* A font file for this program only. */
static bool lx_font_file(const std::string& path) {
    static std::unordered_set<std::string> added;
    if (added.count(path)) return true;
    if (!FcConfigAppFontAddFile(nullptr, (const FcChar8*)path.c_str())) return false;
    added.insert(path);
    lx_fonts_clear();
    return true;
}
#endif
extern "C" int engine_font_add(const char* path) {
    if (!path || !*path) return 0;
    std::string p = path;
    for (char& c : p) if (c == '\\') c = '/';
    std::error_code ec;
    return fs::is_regular_file(p, ec) && lx_font_file(p) ? 1 : 0;
}

/* Windows' own fonts are not here: what stands in for them, and how wide a
   letter of a fixed-width one is (of its height; 0 for the others). */
static const char* lx_stand_in(const std::string& face, double& fixed) {
    fixed = 0;
    auto is = [&](const char* n) { return strcasecmp(face.c_str(), n) == 0; };
    if (is("Consolas")) { fixed = 0.5498; return "monospace"; }
    if (is("Cascadia Mono") || is("Cascadia Code")) { fixed = 0.5859; return "monospace"; }
    if (is("Courier New") || is("Lucida Console")) { fixed = 0.6; return "monospace"; }
    if (is("Segoe UI") || is("Tahoma") || is("Verdana")) return "Roboto";
    if (is("Segoe UI Semibold")) return "Roboto Medium";
    return nullptr;
}

#ifndef __EMSCRIPTEN__
static cairo_scaled_font_t* lx_open(const LxFont& f, FcPattern* pat, double squeeze) {
    /* Italic asked of a font that has none: its letters are leaned over.
       Fontconfig may have marked such a font as slanted, with a matrix for
       the lean, which Cairo does not use. */
    int slant = FC_SLANT_ROMAN;
    FcMatrix* m = nullptr;
    FcPatternGetInteger(pat, FC_SLANT, 0, &slant);
    const bool upright = slant == FC_SLANT_ROMAN || FcPatternGetMatrix(pat, FC_MATRIX, 0, &m) == FcResultMatch;
    const double lean = f.italic && upright ? 0.2 : 0;
    FcPatternDel(pat, FC_MATRIX);
    cairo_font_face_t* face = cairo_ft_font_face_create_for_pattern(pat);
    cairo_font_options_t* opt = cairo_font_options_create();
    cairo_font_options_set_antialias(opt, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(opt, CAIRO_HINT_STYLE_SLIGHT);
    cairo_font_options_set_hint_metrics(opt, CAIRO_HINT_METRICS_ON);
    cairo_matrix_t size, unit;
    cairo_matrix_init(&size, f.size * squeeze, 0, -lean * f.size, f.size, 0, 0);
    cairo_matrix_init_identity(&unit);
    cairo_scaled_font_t* out = cairo_scaled_font_create(face, &size, &unit, opt);
    cairo_font_options_destroy(opt);
    cairo_font_face_destroy(face);
    if (cairo_scaled_font_status(out) != CAIRO_STATUS_SUCCESS) { cairo_scaled_font_destroy(out); return nullptr; }
    return out;
}

static std::string lx_utf8(uint32_t c) {
    std::string s;
    if (c < 0x80) s += (char)c;
    else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
    else { s += (char)(0xF0 | c >> 18); s += (char)(0x80 | (c >> 12 & 63)); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
    return s;
}

static bool lx_glyph_in(cairo_scaled_font_t* font, uint32_t c, unsigned long& index, double& adv) {
    const std::string s = lx_utf8(c);
    cairo_glyph_t* gl = nullptr;
    int n = 0;
    if (cairo_scaled_font_text_to_glyphs(font, 0, 0, s.data(), (int)s.size(), &gl, &n, nullptr, nullptr, nullptr) != CAIRO_STATUS_SUCCESS || n < 1) {
        if (gl) cairo_glyph_free(gl);
        return false;
    }
    index = gl[0].index;
    cairo_text_extents_t e;
    cairo_scaled_font_glyph_extents(font, gl, 1, &e);
    adv = e.x_advance;
    cairo_glyph_free(gl);
    return true;
}

/* The font set right now (engine_set_font and friends). */
static LxFont& lx_font() {
    static std::string key;
    key.assign(g.fontFace);
    const int mix[2] = { g.fontSize, (g.fontBold ? 1 : 0) | (g.fontItalic ? 2 : 0) };
    key.append((const char*)mix, sizeof mix);
    auto it = g_lxFonts.find(key);
    if (it != g_lxFonts.end()) return *it->second;

    LxFont* f = new LxFont;
    f->id = ++g_lxFontIds;
    f->size = std::max(6, g.fontSize);
    f->italic = g.fontItalic != 0;
    g_lxFonts[key] = f;
    const std::string face = g.fontFace.empty() ? std::string("Consolas") : g.fontFace;
    double fixed = 0;
    const char* stand = lx_stand_in(face, fixed);
    FcPattern* p = FcPatternCreate();
    FcPatternAddString(p, FC_FAMILY, (const FcChar8*)face.c_str());
    if (stand) FcPatternAddString(p, FC_FAMILY, (const FcChar8*)stand);
    FcPatternAddInteger(p, FC_WEIGHT, g.fontBold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcPatternAddInteger(p, FC_SLANT, g.fontItalic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcPatternAddDouble(p, FC_PIXEL_SIZE, f->size);
    FcPatternAddBool(p, FC_SCALABLE, 1);
    FcConfigSubstitute(nullptr, p, FcMatchPattern);
    FcDefaultSubstitute(p);
    FcResult res;
    f->set = FcFontSort(nullptr, p, 1, nullptr, &res);
    if (f->set) {
        f->faces.resize((size_t)f->set->nfont);
        for (int i = 0; i < f->set->nfont && i < 400; ++i) f->faces[(size_t)i].pat = FcFontRenderPrepare(nullptr, p, f->set->fonts[i]);
    }
    FcPatternDestroy(p);
    /* the first that opens is the font itself */
    size_t main = 0;
    while (main < f->faces.size() && !(f->faces[main].font = lx_open(*f, f->faces[main].pat, 1))) ++main;
    if (main >= f->faces.size()) {
        static bool said = false;
        if (!said) { said = true; std::fprintf(stderr, "[eyescire] no usable fonts found (is fontconfig set up?)\n"); }
        f->ascent = f->size;
        f->descent = f->size / 4;
        f->faces.clear();
        return *f;
    }
    if (main > 0) {   /* keep the font itself first */
        std::rotate(f->faces.begin(), f->faces.begin() + (ptrdiff_t)main, f->faces.begin() + (ptrdiff_t)main + 1);
        std::rotate(f->set->fonts, f->set->fonts + main, f->set->fonts + main + 1);
    }
    FcChar8* got = nullptr;
    FcPatternGetString(f->faces[0].pat, FC_FAMILY, 0, &got);
    if (fixed > 0 && got && strcasecmp((const char*)got, face.c_str()) != 0) {
        unsigned long ix;
        double adv = 0;
        if (lx_glyph_in(f->faces[0].font, 'M', ix, adv) && adv > 0) {
            LxFont big;
            big.size = 1000;
            if (cairo_scaled_font_t* b = lx_open(big, f->faces[0].pat, 1)) {
                if (lx_glyph_in(b, 'M', ix, adv) && adv > 0) f->squeeze = fixed * 1000 / adv;
                cairo_scaled_font_destroy(b);
            }
            if (cairo_scaled_font_t* n = lx_open(*f, f->faces[0].pat, f->squeeze)) {
                cairo_scaled_font_destroy(f->faces[0].font);
                f->faces[0].font = n;
            }
        }
    }
    cairo_font_extents_t fe{};
    cairo_scaled_font_extents(f->faces[0].font, &fe);
    double up = fe.ascent, down = fe.descent;
    /* the heights Windows uses, when the font has them */
    if (FT_Face ft = cairo_ft_scaled_font_lock_face(f->faces[0].font)) {
        auto* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
        if (os2 && os2->version != 0xFFFF && os2->usWinAscent > 0 && ft->units_per_EM > 0) {
            up = (double)os2->usWinAscent * f->size / ft->units_per_EM;
            down = (double)os2->usWinDescent * f->size / ft->units_per_EM;
        }
        cairo_ft_scaled_font_unlock_face(f->faces[0].font);
    }
    f->ascent = std::max(1, (int)std::floor(up + 0.5));
    f->descent = std::max(0, (int)std::floor(down + 0.5));
    return *f;
}

/* The letter from the font, or from the best font that has it. */
static const LxGlyph& lx_glyph(LxFont& f, uint32_t c) {
    auto it = f.glyphs.find(c);
    if (it != f.glyphs.end()) return it->second;
    LxGlyph out;
    double adv = f.size * 0.5;
    if (!f.faces.empty()) {
        bool ok = false;
        for (size_t i = 0; i < f.faces.size() && !ok; ++i) {
            FcCharSet* cs = nullptr;
            if (!f.faces[i].pat || FcPatternGetCharSet(f.faces[i].pat, FC_CHARSET, 0, &cs) != FcResultMatch || !FcCharSetHasChar(cs, c)) continue;
            if (!f.faces[i].font) f.faces[i].font = lx_open(f, f.faces[i].pat, 1);
            if (!f.faces[i].font || !lx_glyph_in(f.faces[i].font, c, out.index, adv) || out.index == 0) continue;
            out.face = (int)i;
            ok = true;
        }
        if (!ok) lx_glyph_in(f.faces[0].font, c, out.index, adv);   /* the empty box */
    }
    out.adv = (int)std::floor(adv + 0.5);
    return f.glyphs[c] = out;
}

#endif

static std::vector<uint32_t> lx_letters(const char* s) {
    std::vector<uint32_t> out;
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        uint32_t c = *p++;
        int more = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC0 && c < 0xE0 ? 1 : 0;
        bool ok = c < 0x80 || more > 0;
        for (int i = 0; i < more && ok; ++i) ok = (p[i] & 0xC0) == 0x80;
        if (ok && more) {
            c &= more == 1 ? 0x1Fu : more == 2 ? 0x0Fu : 0x07u;
            for (int i = 0; i < more; ++i) c = (c << 6) | (p[i] & 0x3Fu);
            p += more;
        }
        out.push_back(c);   /* a byte that is not UTF-8 counts as Latin-1 */
    }
    return out;
}
static int lx_adv(LxFont& f, uint32_t c) { return c < 32 ? (c == '\t' ? lx_glyph(f, ' ').adv * 4 : 0) : lx_glyph(f, c).adv; }

struct LxLine { size_t from, to; int w; };

/* wrap: the width lines break at (0: only at new lines, -1: never). */
static std::vector<LxLine> lx_lines(LxFont& f, const std::vector<uint32_t>& t, int wrap) {
    std::vector<LxLine> out;
    size_t at = 0;
    for (;;) {
        size_t end = at;
        while (end < t.size() && (wrap < 0 || t[end] != '\n')) ++end;
        size_t from = at;
        while (from < end) {
            int w = 0, wBreak = 0;
            size_t i = from, brk = 0;
            for (; i < end; ++i) {
                const int a = lx_adv(f, t[i]);
                if (t[i] == ' ' || t[i] == '\t') { if (i > from && t[i - 1] != ' ') { brk = i; wBreak = w; } }
                else if (wrap > 0 && w + a > wrap && brk > 0) break;
                w += a;
            }
            if (i < end) {   /* too long: end the line at the last gap */
                out.push_back({ from, brk, wBreak });
                from = brk;
                while (from < end && (t[from] == ' ' || t[from] == '\t')) ++from;
            } else {
                out.push_back({ from, end, w });
                from = end;
            }
        }
        if (at == end) out.push_back({ at, at, 0 });
        if (end >= t.size()) break;
        at = end + 1;
        if (at >= t.size()) break;   /* a last new line adds no empty line */
    }
    return out;
}

/* ha: 0 left, 1 center, 2 right, inside boxW. */
static const LxWords& lx_words(const char* s, int wrap, int boxW, int ha) {
    LxFont& f = lx_font();
    static std::string key;
    const int v[4] = { f.id, wrap, ha ? boxW : 0, ha };
    key.assign((const char*)v, sizeof v);
    key.append(s);
    auto it = g_lxWords.find(key);
    if (it != g_lxWords.end()) return it->second;
    if (g_lxWordsBytes > (size_t)32 << 20 || g_lxWords.size() > 20000) text_cache_clear();

    LxWords W;
    const std::vector<uint32_t> t = lx_letters(s);
    const std::vector<LxLine> lines = lx_lines(f, t, wrap);
    const int lh = f.ascent + f.descent;
    int left = 0, right = 0;
    std::vector<int> x0(lines.size(), 0);
    for (size_t i = 0; i < lines.size(); ++i) {
        W.w = std::max(W.w, lines[i].w);
        if (ha) x0[i] = ha == 1 ? (int)std::floor((boxW - lines[i].w) / 2.0) : boxW - lines[i].w;
        left = i ? std::min(left, x0[i]) : x0[i];
        right = i ? std::max(right, x0[i] + lines[i].w) : x0[i] + lines[i].w;
    }
    W.h = lh * (int)lines.size();
    if (right > left && !f.faces.empty() && (size_t)(right - left) * W.h < (size_t)64 << 20) {
        const int pad = 2 + f.size / 4;   /* letters that lean out of their cell */
        W.ox = left - pad;
        W.oy = -pad;
        W.mw = right - left + 2 * pad;
        W.mh = W.h + 2 * pad;
        W.stride = cairo_format_stride_for_width(CAIRO_FORMAT_A8, W.mw);
        W.a.assign((size_t)W.stride * W.mh, 0);
        cairo_surface_t* sf = cairo_image_surface_create_for_data(W.a.data(), CAIRO_FORMAT_A8, W.mw, W.mh, W.stride);
        cairo_t* cr = cairo_create(sf);
        cairo_set_source_rgba(cr, 1, 1, 1, 1);
        std::vector<cairo_glyph_t> run;
        for (size_t i = 0; i < lines.size(); ++i) {
            int x = x0[i] - W.ox;
            const int y = (int)i * lh + f.ascent - W.oy;
            int face = -1;
            auto flush = [&] {
                if (!run.empty()) {
                    cairo_set_scaled_font(cr, f.faces[(size_t)face].font);
                    cairo_show_glyphs(cr, run.data(), (int)run.size());
                }
                run.clear();
            };
            for (size_t k = lines[i].from; k < lines[i].to; ++k) {
                if (t[k] < 32) { x += lx_adv(f, t[k]); continue; }
                const LxGlyph& gl = lx_glyph(f, t[k]);
                if (gl.face != face) { flush(); face = gl.face; }
                run.push_back({ gl.index, (double)x, (double)y });
                x += gl.adv;
            }
            flush();
        }
        cairo_destroy(cr);
        cairo_surface_destroy(sf);
    }
    g_lxWordsBytes += W.a.size() + 200;
    return g_lxWords[key] = std::move(W);
}

/* Words at (x, y), only inside the box when boxed. */
static void lx_words_draw(const LxWords& W, int x, int y, int bx, int by, int bw, int bh, bool boxed, int r, int g_, int b, int a) {
    if (W.a.empty() || !g.backBits || a <= 0) return;
    if (lx_turned()) {
        cairo_t* cr = lx_begin(); if (!cr) return;
        if (boxed) { cairo_rectangle(cr, bx, by, bw, bh); cairo_clip(cr); }
        cairo_surface_t* m = cairo_image_surface_create_for_data((unsigned char*)W.a.data(), CAIRO_FORMAT_A8, W.mw, W.mh, W.stride);
        lx_color(cr, r, g_, b, a);
        cairo_mask_surface(cr, m, x + W.ox, y + W.oy);
        cairo_restore(cr);
        cairo_surface_destroy(m);
        return;
    }
    const int px = x + W.ox, py = y + W.oy;
    int x0 = std::max(px, 0), y0 = std::max(py, 0), x1 = std::min(px + W.mw, g.backW), y1 = std::min(py + W.mh, g.backH);
    if (boxed) { x0 = std::max(x0, bx); y0 = std::max(y0, by); x1 = std::min(x1, bx + bw); y1 = std::min(y1, by + bh); }
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    const uint32_t col = ((uint32_t)(r & 255) << 16) | ((uint32_t)(g_ & 255) << 8) | (uint32_t)(b & 255);
    const bool ov = ov_shapes_on();
    for (int yy = y0; yy < y1; ++yy) {
        const uint8_t* m = &W.a[(size_t)(yy - py) * W.stride];
        uint32_t* d = g.backBits + (size_t)yy * g.backW;
        for (int xx = x0; xx < x1; ++xx) {
            uint32_t k = m[xx - px];
            if (k == 0) continue;
            if (a < 255) k = k * (uint32_t)a / 255;
            if (k >= 255) { d[xx] = col; continue; }
            if (ov && ov_shape_px(xx, yy, &d[xx], col, (int)k)) continue;
            const uint32_t rb = ((col & 0xFF00FFu) * k + (d[xx] & 0xFF00FFu) * (255 - k) + 0x800080u) >> 8;
            const uint32_t gg = ((col & 0x00FF00u) * k + (d[xx] & 0x00FF00u) * (255 - k) + 0x008000u) >> 8;
            d[xx] = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
        }
    }
}

extern "C" void engine_text_aa(int x, int y, const char* s, int r, int g_, int b, int a) {
    if (!g.backBits || !s || !*s) return;
    if (g_richOn && strchr(s, '[') && rich_box(x, y, 1 << 20, 1 << 20, s, r, g_, b, 0, 0, 0)) return;
    if (tfx_wants()) tfx_draw(0, x, y, 0, 0, s, 0, 0, 0);
    lx_words_draw(lx_words(s, -1, 0, 0), x, y, 0, 0, 0, 0, false, r, g_, b, std::clamp(a, 0, 255));
}
extern "C" void engine_text(int x, int y, const char* s, int r, int g_, int b) { engine_text_aa(x, y, s, r, g_, b, 255); }

static int lx_text_down(int va, int h, int th) { return va == 0 || th >= h ? 0 : va == 1 ? (h - th) / 2 : h - th; }

extern "C" void engine_text_box_align(int x, int y, int w, int h, const char* s, int r, int g_, int b, int ha, int va) {
    if (!g.backBits || !s || !*s || w < 1 || h < 1) return;
    if (g_richOn && strchr(s, '[') && rich_box(x, y, w, h, s, r, g_, b, ha, va, 1)) return;
    if (tfx_wants()) tfx_draw(2, x, y, w, h, s, ha, va, 0);
    const LxWords& W = lx_words(s, w, w, ha);
    lx_words_draw(W, x, y + lx_text_down(va, h, W.h), x, y, w, h, true, r, g_, b, 255);
}
extern "C" void engine_text_box(int x, int y, int w, int h, const char* s, int r, int g_, int b) {
    engine_text_box_align(x, y, w, h, s, r, g_, b, 0, 0);
}

extern "C" void engine_text_px(int x, int y, const char* s, int r, int g_, int b, int scale) {
    if (!g.backBits || !s) return;
    scale = std::clamp(scale, 1, 64);
    if (tfx_wants()) tfx_draw(3, x, y, 0, 0, s, 0, 0, scale);
    if (lx_turned()) {
        cairo_t* cr = lx_begin(); if (!cr) return;
        pixel_font_walk(x, y, s, scale, [&](int px, int py, int sz) { cairo_rectangle(cr, px, py, sz, sz); });
        lx_color(cr, r, g_, b);
        cairo_fill(cr);
        cairo_restore(cr);
        return;
    }
    pixel_font_walk(x, y, s, scale, [&](int px, int py, int sz) { soft_rect(px, py, sz, sz, r, g_, b); });
}

extern "C" int engine_text_width(const char* s) {
    if (!s || !*s) return 0;
    if (g_richOn && strchr(s, '[')) { int rw = 0; if (rich_width(s, &rw)) return rw; }
    LxFont& f = lx_font();
    int w = 0;
    bool ascii = true;
    for (const char* p = s; *p && ascii; ++p) ascii = (unsigned char)*p < 128;
    if (ascii) for (const char* p = s; *p; ++p) w += lx_adv(f, (unsigned char)*p);
    else for (uint32_t c : lx_letters(s)) w += lx_adv(f, c);
    return w;
}
extern "C" int engine_text_height() { const LxFont& f = lx_font(); return f.ascent + f.descent; }
extern "C" int engine_text_box_height(const char* s, int w) {
    if (!s || !*s || w < 1) return 0;
    int rh = 0;
    if (g_richOn && strchr(s, '[') && rich_size(s, w, nullptr, &rh)) return rh;
    LxFont& f = lx_font();
    return (f.ascent + f.descent) * (int)lx_lines(f, lx_letters(s), w).size();
}
/* Centers the letters, not their whole cell. */
extern "C" int engine_text_baseline_y(int rect_y, int rect_h) {
    const LxFont& f = lx_font();
    return rect_y + (rect_h - (f.ascent < 8 ? f.ascent + f.descent : f.ascent)) / 2;
}

extern "C" void engine_set_font_size(int px) { g.fontSize = std::clamp(px, 6, 160); }
extern "C" void engine_set_font(const char* face, int px) {
    if (face && *face) g.fontFace = face;
    if (!g_uiFontOverride.empty()) {
        std::string fam = font_family_for(g_uiFontOverride);
        if (!fam.empty()) g.fontFace = fam;
    }
    engine_set_font_size(px);
}
extern "C" void engine_set_font_ui(const char* face, int px) { engine_set_font(face, px); }
extern "C" void engine_set_font_bold(int on) { g.fontBold = on ? 1 : 0; }
static void set_font_italic(int on) { g.fontItalic = on ? 1 : 0; }
static int text_ascent_now() { return lx_font().ascent; }
