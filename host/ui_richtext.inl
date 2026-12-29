/* Rich text: markers inside game UI words.

     [b]bold[/b]  [i]italic[/i]  [color=yellow]..[/color]  [color=#ffcc00]
     [size=24]..[/size]  [img=coin.png]  [[ for a literal [

   Only while game UI draws (engine_rich_set); words without a known marker
   take the plain text path unchanged. Each run is drawn with engine_text, so
   outlines, shadows and the hover tilt work as for plain words. */

static float g_richScale = 1.f;   /* screen px per canvas px, for [size=N] */

struct RichStyle { int bold, italic, r, g, b, px; };
struct RichTok {
    int kind = 0;          /* 0 word, 1 space, 2 line break, 3 picture */
    std::string text;      /* the words, or the picture path */
    RichStyle st{};
    int img = 0;
    int w = 0, asc = 0, desc = 0;
};
struct RichLine { int first = 0, last = 0, w = 0, asc = 0, desc = 0; };

static bool rich_color(std::string v, int& r, int& g_, int& b) {
    for (char& c : v) c = (char)tolower((unsigned char)c);
    while (!v.empty() && (v.back() == ' ' || v.back() == '"' || v.back() == '\'')) v.pop_back();
    while (!v.empty() && (v[0] == ' ' || v[0] == '"' || v[0] == '\'')) v.erase(0, 1);
    if (!v.empty() && v[0] == '#') {
        auto hx = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return -1;
        };
        std::string h = v.substr(1);
        for (char c : h) if (hx(c) < 0) return false;
        if (h.size() == 3) { r = hx(h[0]) * 17; g_ = hx(h[1]) * 17; b = hx(h[2]) * 17; return true; }
        if (h.size() == 6) {
            r = hx(h[0]) * 16 + hx(h[1]); g_ = hx(h[2]) * 16 + hx(h[3]); b = hx(h[4]) * 16 + hx(h[5]);
            return true;
        }
        return false;
    }
    static const struct { const char* n; int r, g, b; } kNames[] = {
        {"white", 255, 255, 255}, {"black", 0, 0, 0}, {"red", 240, 80, 80}, {"green", 90, 210, 120},
        {"blue", 90, 150, 255}, {"yellow", 255, 214, 70}, {"orange", 255, 160, 60}, {"purple", 180, 120, 255},
        {"pink", 255, 130, 190}, {"gray", 150, 156, 168}, {"grey", 150, 156, 168}, {"cyan", 80, 220, 230},
        {"gold", 255, 200, 60}, {"lime", 170, 240, 80}, {"brown", 170, 110, 60}, {"silver", 200, 204, 212},
    };
    for (const auto& k : kNames) if (v == k.n) { r = k.r; g_ = k.g; b = k.b; return true; }
    return false;
}

/* Splits the words into runs. False when there is no known marker. */
static bool rich_parse(const char* s, int r, int g_, int b, std::vector<RichTok>& out) {
    const RichStyle base{g.fontBold, g.fontItalic, r, g_, b, g.fontSize};
    RichStyle cur = base;
    int boldDepth = 0, italicDepth = 0;
    std::vector<int> colors, sizes;
    bool any = false;
    std::string buf;
    int bufKind = -1;
    auto flush = [&]() {
        if (buf.empty()) return;
        RichTok t; t.kind = bufKind; t.text = buf; t.st = cur;
        out.push_back(std::move(t));
        buf.clear();
    };
    auto add = [&](char c, int kind) {
        if (kind != bufKind) flush();
        bufKind = kind;
        buf += c;
    };
    const char* p = s;
    while (*p) {
        const char c = *p;
        if (c == '[') {
            if (p[1] == '[') { add('[', 0); p += 2; continue; }
            const char* e = strchr(p + 1, ']');
            if (e && e - p < 260) {
                std::string tag(p + 1, e);
                std::string name = tag, val;
                const size_t eq = tag.find('=');
                if (eq != std::string::npos) { name = tag.substr(0, eq); val = tag.substr(eq + 1); }
                for (char& ch : name) ch = (char)tolower((unsigned char)ch);
                while (!name.empty() && name.back() == ' ') name.pop_back();
                int kind = 0;   /* 0 unknown */
                int cr = 0, cg = 0, cb = 0, n = 0;
                if (name == "b" && val.empty()) kind = 1;
                else if (name == "/b") kind = 2;
                else if (name == "i" && val.empty()) kind = 3;
                else if (name == "/i") kind = 4;
                else if (name == "color" && rich_color(val, cr, cg, cb)) kind = 5;
                else if (name == "/color") kind = 6;
                else if (name == "size" && (n = atoi(val.c_str())) > 0) kind = 7;
                else if (name == "/size") kind = 8;
                else if (name == "img" && !val.empty()) kind = 9;
                if (kind) {
                    flush();
                    bufKind = -1;
                    any = true;
                    switch (kind) {
                    case 1: boldDepth++; break;
                    case 2: if (boldDepth > 0) boldDepth--; break;
                    case 3: italicDepth++; break;
                    case 4: if (italicDepth > 0) italicDepth--; break;
                    case 5: colors.push_back((cur.r << 16) | (cur.g << 8) | cur.b); cur.r = cr; cur.g = cg; cur.b = cb; break;
                    case 6:
                        if (!colors.empty()) {
                            const int v = colors.back(); colors.pop_back();
                            cur.r = (v >> 16) & 255; cur.g = (v >> 8) & 255; cur.b = v & 255;
                        }
                        break;
                    case 7: {
                        sizes.push_back(cur.px);
                        int px = (int)lroundf((float)n * g_richScale);
                        cur.px = std::clamp(px, 6, 160);
                        break;
                    }
                    case 8: if (!sizes.empty()) { cur.px = sizes.back(); sizes.pop_back(); } break;
                    case 9: {
                        RichTok t; t.kind = 3; t.st = cur;
                        t.text = val;
                        while (!t.text.empty() && (t.text.back() == ' ' || t.text.back() == '"')) t.text.pop_back();
                        while (!t.text.empty() && (t.text[0] == ' ' || t.text[0] == '"')) t.text.erase(0, 1);
                        out.push_back(std::move(t));
                        break;
                    }
                    }
                    cur.bold = (base.bold || boldDepth > 0) ? 1 : 0;
                    cur.italic = (base.italic || italicDepth > 0) ? 1 : 0;
                    p = e + 1;
                    continue;
                }
            }
        }
        if (c == '\n') {
            flush(); bufKind = -1;
            RichTok t; t.kind = 2; t.st = cur;
            out.push_back(std::move(t));
            ++p;
            continue;
        }
        if (c == '\r') { ++p; continue; }
        add(c == '\t' ? ' ' : c, (c == ' ' || c == '\t') ? 1 : 0);
        ++p;
    }
    flush();
    return any;
}

static void rich_font(const RichStyle& st) {
    g.fontBold = st.bold;
    set_font_italic(st.italic);
    engine_set_font_size(st.px);
}

static int rich_image(const std::string& rel) {
    if (rel.empty()) return 0;
    std::string path = rel;
    const bool abs = rel[0] == '/' || rel[0] == '\\' || (rel.size() > 1 && rel[1] == ':');
    if (!abs && !g.projRoot.empty()) {
        path = g.projRoot;
        if (path.back() != '/' && path.back() != '\\') path += '/';
        path += rel;
    }
    return engine_image_load_cached(path.c_str());
}

/* Measures every run with its own font. */
static void rich_measure(std::vector<RichTok>& toks) {
    for (RichTok& t : toks) {
        rich_font(t.st);
        const int asc = text_ascent_now();
        int hgt = engine_text_height();
        if (hgt <= asc) hgt = asc + std::max(2, t.st.px / 4);
        if (t.kind == 3) {
            t.img = rich_image(t.text);
            const int h = std::max(6, t.st.px * 6 / 5);
            int w = h;
            if (t.img) {
                const int iw = engine_image_w(t.img), ih = engine_image_h(t.img);
                if (iw > 0 && ih > 0) w = std::max(1, h * iw / ih);
            }
            const int mid = t.st.px * 35 / 100;   /* the middle of small letters above the baseline */
            t.w = w + std::max(1, t.st.px / 8);
            t.asc = mid + h / 2;
            t.desc = h - t.asc;
            if (t.desc < hgt - asc) t.desc = hgt - asc;
            if (t.asc < asc) t.asc = asc;
            continue;
        }
        t.asc = asc;
        t.desc = hgt - asc;
        t.w = (t.kind == 0 || t.kind == 1) ? engine_text_width(t.text.c_str()) : 0;
    }
}

static void rich_lines(const std::vector<RichTok>& toks, int maxw, const RichStyle& base,
                       std::vector<RichLine>& lines) {
    rich_font(base);
    const int basc = text_ascent_now();
    int bh = engine_text_height();
    if (bh <= basc) bh = basc + std::max(2, base.px / 4);
    RichLine ln; ln.first = 0; ln.last = 0;
    int x = 0;
    auto finish = [&](int end) {
        ln.last = end;
        if (ln.asc == 0 && ln.desc == 0) { ln.asc = basc; ln.desc = bh - basc; }
        lines.push_back(ln);
        ln = RichLine{}; ln.first = end; ln.last = end;
        x = 0;
    };
    const int n = (int)toks.size();
    for (int i = 0; i < n; ++i) {
        const RichTok& t = toks[i];
        if (t.kind == 2) { finish(i); ln.first = i + 1; continue; }
        if (t.kind == 1) {
            if (x == 0) { if (ln.first == i) ln.first = i + 1; continue; }   /* no space at a line start */
            x += t.w;
            continue;
        }
        /* words and pictures that touch wrap together */
        const bool groupStart = i == 0 || toks[i - 1].kind == 1 || toks[i - 1].kind == 2;
        if (groupStart && maxw > 0 && x > 0) {
            int gw = 0;
            for (int j = i; j < n && (toks[j].kind == 0 || toks[j].kind == 3); ++j) gw += toks[j].w;
            if (x + gw > maxw) { finish(i); ln.first = i; }
        }
        x += t.w;
        if (x > ln.w) ln.w = x;
        ln.asc = std::max(ln.asc, t.asc);
        ln.desc = std::max(ln.desc, t.desc);
    }
    finish(n);
}

static bool rich_box(int x, int y, int w, int h, const char* s, int r, int g_, int b, int ha, int va, int wrap) {
    std::vector<RichTok> toks;
    const int keepBold = g.fontBold, keepItalic = g.fontItalic, keepPx = g.fontSize;
    const RichStyle base{keepBold, keepItalic, r, g_, b, keepPx};
    if (!rich_parse(s, r, g_, b, toks)) return false;
    g_richOn = 0;   /* a run with a literal [ is measured as plain words */
    rich_measure(toks);
    std::vector<RichLine> lines;
    rich_lines(toks, wrap ? w : 0, base, lines);
    int total = 0;
    for (const RichLine& l : lines) total += l.asc + l.desc;
    int ty = y;
    if (va == 1 && total < h) ty = y + (h - total) / 2;
    else if (va == 2 && total < h) ty = y + h - total;
    for (const RichLine& l : lines) {
        int lx = x;
        if (ha == 1) lx = x + (w - l.w) / 2;
        else if (ha == 2) lx = x + w - l.w;
        const int base_y = ty + l.asc;
        int cx = lx;
        for (int i = l.first; i < l.last && i < (int)toks.size(); ++i) {
            const RichTok& t = toks[i];
            if (t.kind == 2) continue;
            if (t.kind == 1) { if (cx != lx) cx += t.w; continue; }
            if (t.kind == 3) {
                const int ih = std::max(6, t.st.px * 6 / 5);
                const int iw = t.w - std::max(1, t.st.px / 8);
                const int mid = t.st.px * 35 / 100;
                if (t.img) engine_image_blit_scaled_rot_a(t.img, cx, base_y - mid - ih / 2, iw, ih, 0, 255);
                cx += t.w;
                continue;
            }
            rich_font(t.st);
            engine_text(cx, base_y - t.asc, t.text.c_str(), t.st.r, t.st.g, t.st.b);
            cx += t.w;
        }
        ty += l.asc + l.desc;
    }
    g.fontBold = keepBold;
    set_font_italic(keepItalic);
    engine_set_font_size(keepPx);
    g_richOn = 1;
    return true;
}

static bool rich_size(const char* s, int wrapW, int* outW, int* outH) {
    std::vector<RichTok> toks;
    const int keepBold = g.fontBold, keepItalic = g.fontItalic, keepPx = g.fontSize;
    const RichStyle base{keepBold, keepItalic, 255, 255, 255, keepPx};
    if (!rich_parse(s, 255, 255, 255, toks)) return false;
    g_richOn = 0;
    rich_measure(toks);
    std::vector<RichLine> lines;
    rich_lines(toks, wrapW, base, lines);
    int w = 0, h = 0;
    for (const RichLine& l : lines) { w = std::max(w, l.w); h += l.asc + l.desc; }
    g.fontBold = keepBold;
    set_font_italic(keepItalic);
    engine_set_font_size(keepPx);
    g_richOn = 1;
    if (outW) *outW = w;
    if (outH) *outH = h;
    return true;
}
static bool rich_width(const char* s, int* out) { return rich_size(s, 0, out, nullptr); }

/* Game UI turns markers on while it draws; returns what it was. */
extern "C" int engine_rich_set(int on, float scale) {
    const int was = g_richOn;
    g_richOn = on ? 1 : 0;
    if (scale > 0.01f) g_richScale = scale;
    return was;
}

/* The words without their markers (pictures dropped), for the pixel font. */
extern "C" const char* engine_rich_plain(const char* s) {
    static std::string out;
    out.clear();
    if (!s) return "";
    std::vector<RichTok> toks;
    if (!rich_parse(s, 255, 255, 255, toks)) { out = s; return out.c_str(); }
    for (const RichTok& t : toks) {
        if (t.kind == 0 || t.kind == 1) out += t.text;
        else if (t.kind == 2) out += '\n';
    }
    return out.c_str();
}
