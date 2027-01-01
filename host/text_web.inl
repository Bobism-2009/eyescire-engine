/* Fonts on the web: the game's own font files through FreeType, and whatever
   the browser has for the faces and letters those do not cover (Consolas,
   Chinese, symbols). Measuring, wrapping and drawing words is the Linux code.
   Included by text_linux.inl. */

struct LxFace { cairo_scaled_font_t* font = nullptr; };
struct LxFont {
    int id = 0;
    int size = 14;
    int ascent = 0, descent = 0;
    std::vector<LxFace> faces;       /* best first; the browser's is the last */
    std::unordered_map<uint32_t, LxGlyph> glyphs;
};
static std::unordered_map<std::string, LxFont*> g_lxFonts;
static int g_lxFontIds = 0;

static void text_cache_clear();

static void lx_fonts_clear() {
    text_cache_clear();
    for (auto& kv : g_lxFonts) {
        for (LxFace& f : kv.second->faces) cairo_scaled_font_destroy(f.font);
        delete kv.second;
    }
    g_lxFonts.clear();
}

struct WebFontFile { std::string path, family, full, bytes; int weight = 400; bool italic = false; };
static std::vector<std::unique_ptr<WebFontFile>> g_webFonts;

static bool lx_font_file(const std::string& path) {
    for (const auto& f : g_webFonts) if (f->path == path) return true;
    std::ifstream in(path, std::ios::binary);
    auto f = std::make_unique<WebFontFile>();
    f->path = path;
    f->bytes.assign(std::istreambuf_iterator<char>(in), {});
    cairo_scaled_font_t* font = f->bytes.empty() ? nullptr : cairo_web_font(f->bytes.data(), f->bytes.size(), 16, 16, 0);
    if (!font) return false;
    const FT_Face ft = font->face;
    f->family = ft->family_name ? ft->family_name : "";
    f->full = f->family + (ft->style_name ? std::string(" ") + ft->style_name : "");
    f->italic = (ft->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
    auto* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
    f->weight = os2 && os2->usWeightClass >= 100 ? os2->usWeightClass : ft->style_flags & FT_STYLE_FLAG_BOLD ? 700 : 400;
    cairo_scaled_font_destroy(font);
    g_webFonts.push_back(std::move(f));
    lx_fonts_clear();
    return true;
}

static const WebFontFile* web_font_pick(const std::string& face, int weight, bool italic) {
    const WebFontFile* best = nullptr;
    int least = 1 << 30;
    for (const auto& f : g_webFonts) {
        const bool named = strcasecmp(f->full.c_str(), face.c_str()) == 0;
        if (!named && strcasecmp(f->family.c_str(), face.c_str()) != 0) continue;
        const int off = (named ? 0 : std::abs(f->weight - weight)) + (f->italic != italic ? 50 : 0);
        if (off < least) { least = off; best = f.get(); }
    }
    return best;
}
static cairo_scaled_font_t* web_font_open(const WebFontFile* f, int size, bool italic) {
    return f ? cairo_web_font(f->bytes.data(), f->bytes.size(), size, size, italic && !f->italic ? 0.2 : 0) : nullptr;
}

static bool lx_glyph_in(cairo_scaled_font_t* font, uint32_t c, unsigned long& index, double& adv) {
    if (!font->face) { index = c; adv = cairo_web_letter_width(font, c); return true; }
    index = FT_Get_Char_Index(font->face, c);
    if (FT_Load_Glyph(font->face, (FT_UInt)index, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP)) return false;
    adv = font->face->glyph->advance.x / 64.0;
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
    g_lxFonts[key] = f;
    const std::string face = g.fontFace.empty() ? std::string("Consolas") : g.fontFace;
    const bool italic = g.fontItalic != 0;
    const int weight = g.fontBold ? 700 : 400;
    double fixed = 0;
    const char* stand = lx_stand_in(face, fixed);
    const WebFontFile* file = web_font_pick(face, weight, italic);
    if (!file && stand && fixed == 0) file = web_font_pick(stand, weight, italic);
    if (file) f->faces.push_back({ web_font_open(file, f->size, italic) });
    const std::string css = (italic ? "italic " : "") + std::string(g.fontBold ? "bold " : "") + "%gpx \"" + face + "\"" +
                            (fixed > 0 ? ", monospace" : ", Roboto, sans-serif");
    cairo_scaled_font_t* page = cairo_web_page_font(css, f->size);
    if (fixed > 0) {
        const double w = cairo_web_letter_width(page, 'M');
        if (w > 0) page->squeeze = fixed * f->size / w;
    }
    f->faces.push_back({ page });
    /* the heights Windows uses, when the font has them */
    cairo_font_extents_t fe{};
    cairo_scaled_font_extents(f->faces[0].font, &fe);
    double up = fe.ascent, down = fe.descent;
    if (const FT_Face ft = f->faces[0].font->face) {
        auto* os2 = (TT_OS2*)FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
        if (os2 && os2->version != 0xFFFF && os2->usWinAscent > 0 && ft->units_per_EM > 0) {
            up = (double)os2->usWinAscent * f->size / ft->units_per_EM;
            down = (double)os2->usWinDescent * f->size / ft->units_per_EM;
        }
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
    for (size_t i = 0; i < f.faces.size(); ++i) {
        if (!lx_glyph_in(f.faces[i].font, c, out.index, adv) || out.index == 0) continue;
        out.face = (int)i;
        break;
    }
    out.adv = (int)std::floor(adv + 0.5);
    return f.glyphs[c] = out;
}
