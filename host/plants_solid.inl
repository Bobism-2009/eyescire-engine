/* What is solid in a .plants file (filament_plants.inl draws it): trunks as
   upright cylinders, rocks, logs and stumps as hulls. Read straight from the
   file, whose second and fourth blocks are where things stand and what each
   kind is to walk into. Included by engine.cpp before physics_jolt.inl, in no
   namespace. Scene units: 100 px a metre, y down. */
struct PlantSolidKind { int type = 0; float x = 0, z = 0, r = 0, h = 0; std::vector<float> pts; };   /* metres */
struct PlantSolidSet {
    std::vector<PlantSolidKind> kind;
    std::vector<float> at;          /* nine numbers each: x, up, north, size, turn, slope, dry, snow, kind */
};

static const PlantSolidSet& plants_solid(const std::string& path) {
    static std::unordered_map<std::string, std::pair<long long, PlantSolidSet>> have;
    std::error_code ec;
    const auto t = fs::last_write_time(path, ec);
    const long long stamp = ec ? 1 : (long long)t.time_since_epoch().count();
    auto it = have.find(path);
    if (it != have.end() && it->second.first == stamp) return it->second.second;
    PlantSolidSet& s = have[path].second;
    have[path].first = stamp;
    s = PlantSolidSet();
    const std::vector<uint8_t> b = content_read_bytes(path);
    auto rd = [](const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; };
    if (b.size() < 44 || std::memcmp(b.data(), "ESPLANTZ", 8) != 0) return s;
    const uint32_t n = rd(&b[8]);
    if (n < 4 || n > 64 || b.size() < 12 + 8 * (size_t)n) return s;
    std::vector<uint8_t> part[4];
    size_t from = 12 + 8 * (size_t)n;
    for (uint32_t i = 0; i < 4; ++i) {
        const size_t raw = rd(&b[12 + 8 * i]), z = rd(&b[16 + 8 * i]);
        if (z > b.size() - from || raw > (256u << 20)) return s;
        if (i == 1 || i == 3) {
            part[i].resize(raw);
            if (raw && stbi_zlib_decode_buffer((char*)part[i].data(), (int)raw, (const char*)&b[from], (int)z) != (int)raw) return s;
        }
        from += z;
    }
    size_t at = 0;
    const std::vector<uint8_t>& q = part[3];
    bool bad = false;
    auto u = [&]() -> uint32_t { if (at + 4 > q.size()) { bad = true; return 0; } const uint32_t v = rd(&q[at]); at += 4; return v; };
    auto f = [&]() { const uint32_t v = u(); float w; std::memcpy(&w, &v, 4); return std::isfinite(w) ? w : 0.f; };
    std::vector<PlantSolidKind> kinds;
    for (uint32_t i = 0, k = u(); i < k && !bad; ++i) {
        PlantSolidKind p;
        p.type = (int)u();
        if (p.type == 1) { p.x = f(); p.z = f(); p.r = f(); p.h = f(); }
        if (p.type == 2) for (uint32_t j = 0, m = std::min(u(), 256u) * 3; j < m; ++j) { const float v = f(); p.pts.push_back(v); p.r = std::max(p.r, j % 3 == 1 ? 0.f : std::abs(v)); if (j % 3 == 1) p.h = std::max(p.h, v); }
        kinds.push_back(std::move(p));
    }
    if (bad) return s;
    s.at.resize(part[1].size() / 36 * 9);
    std::memcpy(s.at.data(), part[1].data(), s.at.size() * 4);
    for (size_t i = 8; i < s.at.size(); i += 9) if (!(s.at[i] >= 0.f && s.at[i] < (float)kinds.size())) { s.at.clear(); return s; }
    s.kind = std::move(kinds);
    return s;
}

/* Calls f(kind, its nine numbers) for everything solid within a box of the
   scene (px, x and z). */
template <class F> static void plants_each_solid(float x0, float z0, float x1, float z1, F&& f) {
    for (int i = 0; i < (int)g.entities.size(); ++i) {
        const Entity& e = g.entities[i];
        if (!e.active || e.kind != "model" || e.model.size() < 8 || e.model.compare(e.model.size() - 7, 7, ".plants") != 0 || !entity_shown(i)) continue;
        const PlantSolidSet& s = plants_solid(asset_resolve(e.model));
        for (size_t k = 0; k + 8 < s.at.size(); k += 9) {
            const float* p = &s.at[k];
            if (p[0] * 100.f < x0 || p[0] * 100.f > x1 || p[2] * 100.f < z0 || p[2] * 100.f > z1) continue;
            const PlantSolidKind& q = s.kind[(size_t)p[8]];
            if (q.type) f(q, p);
        }
    }
}

/* For finding ways and for seeing: trunks, and rocks as upright cylinders,
   added to out as eyescire_forest_trunks gives them. */
static void plants_trunks(std::vector<float>& out, float x0, float z0, float x1, float z1) {
    const float more = 500.f;
    plants_each_solid(std::min(x0, x1) - more, std::min(z0, z1) - more, std::max(x0, x1) + more, std::max(z0, z1) + more, [&](const PlantSolidKind& q, const float* p) {
        const float s = p[3] * 100.f, c = std::cos(p[4]), n = std::sin(p[4]), hh = q.h * 0.5f * s;
        if (q.type == 2 && q.h * s < 30.f) return;   /* low enough to step over */
        out.insert(out.end(), { p[0] * 100.f + (c * q.x + n * q.z) * s, -p[1] * 100.f - hh, p[2] * 100.f - (-n * q.x + c * q.z) * s, q.r * s * (q.type == 2 ? 0.8f : 1.f), hh });
    });
}
