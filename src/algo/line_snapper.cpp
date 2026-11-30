#include "line_snapper.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace geometron::algo {

namespace {

double dist2(const Coord& a, const Coord& b) {
    const double dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

bool same_xy(const Coord& a, const Coord& b) { return a.x == b.x && a.y == b.y; }

double polyline_length(const std::vector<Coord>& p) {
    double l = 0;
    for (size_t i = 1; i < p.size(); ++i) l += std::sqrt(dist2(p[i - 1], p[i]));
    return l;
}

// Doppio dell'area con segno di un anello aperto (positivo = antiorario).
double signed_area2(const std::vector<Coord>& r) {
    double a = 0;
    for (size_t i = 0, n = r.size(); i < n; ++i) {
        const Coord& p = r[i];
        const Coord& q = r[(i + 1) % n];
        a += p.x * q.y - q.x * p.y;
    }
    return a;
}

void remove_consecutive_duplicates(std::vector<Coord>& r, std::vector<char>& locked) {
    if (r.size() < 2) return;
    std::vector<Coord> out;
    std::vector<char> lo;
    out.reserve(r.size());
    for (size_t i = 0; i < r.size(); ++i) {
        if (!out.empty() && same_xy(out.back(), r[i])) { lo.back() = lo.back() || locked[i]; continue; }
        out.push_back(r[i]);
        lo.push_back(locked[i]);
    }
    while (out.size() > 1 && same_xy(out.front(), out.back())) {     // anello aperto: niente chiusura
        lo.front() = lo.front() || lo.back();
        out.pop_back();
        lo.pop_back();
    }
    r.swap(out);
    locked.swap(lo);
}

// Coordinate di una sequenza GEOS.
std::vector<Coord> read_seq(GEOSContextHandle_t ctx, const GEOSCoordSequence* seq) {
    unsigned n = 0;
    GEOSCoordSeq_getSize_r(ctx, seq, &n);
    std::vector<double> buf(static_cast<size_t>(n) * 3);
    if (n && !GEOSCoordSeq_copyToBuffer_r(ctx, seq, buf.data(), 1, 0))
        throw std::runtime_error("GEOS: impossibile leggere le coordinate");
    std::vector<Coord> out(n);
    for (unsigned i = 0; i < n; ++i) out[i] = Coord{ buf[i * 3], buf[i * 3 + 1], buf[i * 3 + 2] };
    return out;
}

GEOSCoordSequence* make_seq(GEOSContextHandle_t ctx, const std::vector<Coord>& pts, bool close, bool has_z) {
    const int stride = has_z ? 3 : 2;
    std::vector<double> buf;
    buf.reserve((pts.size() + 1) * stride);
    auto push = [&](const Coord& c) {
        buf.push_back(c.x); buf.push_back(c.y);
        if (has_z) buf.push_back(c.z);
    };
    for (const auto& c : pts) push(c);
    size_t n = pts.size();
    if (close && n > 0 && !same_xy(pts.front(), pts.back())) { push(pts.front()); ++n; }
    GEOSCoordSequence* s = GEOSCoordSeq_copyFromBuffer_r(ctx, buf.data(), static_cast<unsigned>(n), has_z ? 1 : 0, 0);
    if (!s) throw std::runtime_error("GEOS: impossibile creare la sequenza di coordinate");
    return s;
}

struct PreparedHolder {
    GEOSContextHandle_t ctx;
    GEOSGeometry* geom = nullptr;
    const GEOSPreparedGeometry* prep = nullptr;
    PreparedHolder(GEOSContextHandle_t c, GEOSGeometry* g) : ctx(c), geom(g) {
        if (!geom) throw std::runtime_error("GEOS: geometria non valida per la preparazione");
        prep = GEOSPrepare_r(ctx, geom);
        if (!prep) { GEOSGeom_destroy_r(ctx, geom); throw std::runtime_error("GEOS: GEOSPrepare fallita"); }
    }
    ~PreparedHolder() {
        if (prep) GEOSPreparedGeom_destroy_r(ctx, prep);
        if (geom) GEOSGeom_destroy_r(ctx, geom);
    }
    PreparedHolder(const PreparedHolder&) = delete;
    PreparedHolder& operator=(const PreparedHolder&) = delete;
};

void tree_collect(void* item, void* userdata) {
    auto* out = static_cast<std::vector<size_t>*>(userdata);
    out->push_back(reinterpret_cast<size_t>(item) - 1);
}

} // namespace

// ------------------------------------------------------------- extract_lines

std::vector<SnapLine> extract_lines(GEOSContextHandle_t ctx, const io::Layer& layer) {
    std::vector<SnapLine> lines;
    for (size_t i = 0; i < layer.size(); ++i) {
        const GEOSGeometry* g = layer.geometry(i);
        if (!g) continue;
        const int ng = GEOSGetNumGeometries_r(ctx, g);
        for (int k = 0; k < ng; ++k) {
            const GEOSGeometry* part = GEOSGetGeometryN_r(ctx, g, k);
            const int t = GEOSGeomTypeId_r(ctx, part);
            if (t != GEOS_LINESTRING && t != GEOS_LINEARRING) continue;
            SnapLine sl;
            sl.feature = i;
            sl.pts = read_seq(ctx, GEOSGeom_getCoordSeq_r(ctx, part));
            // Vertici consecutivi duplicati non portano informazione
            std::vector<Coord> clean;
            for (const auto& c : sl.pts) if (clean.empty() || !same_xy(clean.back(), c)) clean.push_back(c);
            sl.pts.swap(clean);
            if (sl.pts.size() < 2) continue;
            sl.minx = sl.maxx = sl.pts[0].x;
            sl.miny = sl.maxy = sl.pts[0].y;
            for (const auto& c : sl.pts) {
                sl.minx = std::min(sl.minx, c.x); sl.maxx = std::max(sl.maxx, c.x);
                sl.miny = std::min(sl.miny, c.y); sl.maxy = std::max(sl.maxy, c.y);
            }
            lines.push_back(std::move(sl));
        }
    }
    return lines;
}

// --------------------------------------------------------------- LineSnapper

LineSnapper::LineSnapper(GEOSContextHandle_t ctx, const std::vector<SnapLine>& lines, double tolerance)
    : ctx_(ctx), lines_(lines), tol_(tolerance) {
    if (!(tol_ > 0)) throw std::invalid_argument("la tolleranza deve essere positiva");
    tree_ = GEOSSTRtree_create_r(ctx_, 10);
    if (!tree_) throw std::runtime_error("GEOS: impossibile creare l'STRtree");
    envelopes_.reserve(lines_.size());
    for (size_t i = 0; i < lines_.size(); ++i) {
        const SnapLine& l = lines_[i];
        // Rettangolo allargato della tolleranza: la query usa l'envelope del poligono.
        GEOSGeometry* env = GEOSGeom_createRectangle_r(ctx_, l.minx - tol_, l.miny - tol_, l.maxx + tol_, l.maxy + tol_);
        if (!env) throw std::runtime_error("GEOS: impossibile creare l'envelope");
        envelopes_.push_back(env);
        GEOSSTRtree_insert_r(ctx_, tree_, env, reinterpret_cast<void*>(i + 1));
    }
}

LineSnapper::~LineSnapper() {
    if (tree_) GEOSSTRtree_destroy_r(ctx_, tree_);
    for (auto* g : envelopes_) GEOSGeom_destroy_r(ctx_, g);
}

std::vector<size_t> LineSnapper::query(double minx, double miny, double maxx, double maxy) {
    std::vector<size_t> out;
    GEOSGeometry* q = GEOSGeom_createRectangle_r(ctx_, minx, miny, maxx, maxy);
    if (!q) throw std::runtime_error("GEOS: impossibile creare il rettangolo di query");
    GEOSSTRtree_query_r(ctx_, tree_, q, &tree_collect, &out);
    GEOSGeom_destroy_r(ctx_, q);
    std::sort(out.begin(), out.end());      // ordine deterministico, indipendente dall'albero
    return out;
}

GEOSGeometry* LineSnapper::make_linestring(const std::vector<Coord>& pts, bool close) const {
    GEOSGeometry* g = GEOSGeom_createLineString_r(ctx_, make_seq(ctx_, pts, close, false));
    if (!g) throw std::runtime_error("GEOS: impossibile creare la linea");
    return g;
}

bool LineSnapper::within(const GEOSPreparedGeometry* prep, double x, double y) const {
    GEOSGeometry* p = GEOSGeom_createPointFromXY_r(ctx_, x, y);
    if (!p) throw std::runtime_error("GEOS: impossibile creare il punto");
    char r = GEOSPreparedDistanceWithin_r(ctx_, prep, p, tol_);
    GEOSGeom_destroy_r(ctx_, p);
    if (r == 2) throw std::runtime_error("GEOS: errore in GEOSPreparedDistanceWithin");
    return r == 1;
}

LineSnapper::Projection LineSnapper::project(const std::vector<Coord>& ring, const Coord& p) const {
    // Anello aperto di m vertici: il segmento k va da ring[k] a ring[(k+1)%m].
    const size_t m = ring.size();
    Projection best{ 0.0, -1.0 };
    for (size_t k = 0; k < m; ++k) {
        const Coord& a = ring[k];
        const Coord& b = ring[(k + 1) % m];
        const double dx = b.x - a.x, dy = b.y - a.y;
        const double len2 = dx * dx + dy * dy;
        double t = 0;
        if (len2 > 0) t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0);
        const double qx = a.x + t * dx - p.x, qy = a.y + t * dy - p.y;
        const double d = qx * qx + qy * qy;
        if (best.dist < 0 || d < best.dist) {
            double pos = double(k) + t;
            if (pos >= double(m)) pos -= double(m);
            best = Projection{ pos, d };
        }
    }
    best.dist = std::sqrt(best.dist);
    return best;
}

double LineSnapper::arc_length(const std::vector<Coord>& ring, double from, double to) const {
    // Lunghezza lungo l'anello (verso crescente) dalla posizione from alla posizione to.
    const size_t m = ring.size();
    auto seg_len = [&](size_t k) { return std::sqrt(dist2(ring[k], ring[(k + 1) % m])); };
    double d = to - from;
    if (d < 0) d += double(m);
    double len = 0;
    double pos = from;
    double remaining = d;
    while (remaining > 1e-15) {
        size_t k = static_cast<size_t>(std::floor(pos)) % m;
        double t0 = pos - std::floor(pos);
        double step = std::min(1.0 - t0, remaining);
        len += step * seg_len(k);
        remaining -= step;
        pos += step;
        if (pos >= double(m)) pos -= double(m);
    }
    return len;
}

bool LineSnapper::apply_run(std::vector<Coord>& ring, std::vector<char>& locked, const std::vector<Coord>& run, SnapStats& stats) {
    const size_t m = ring.size();
    if (m < 3 || run.size() < 2) return false;
    const double dm = double(m);

    const Projection pa = project(ring, run.front());
    const Projection pb = project(ring, run.back());
    const double run_len = polyline_length(run);

    PreparedHolder run_geom(ctx_, make_linestring(run, false));

    // Distanza ciclica (verso crescente) dalla posizione 'from' al vertice v.
    auto cyc = [&](double from, size_t v) { double d = double(v) - from; if (d < 0) d += dm; return d; };

    auto in_run = [&](const Coord& c) {
        for (const auto& r : run) if (same_xy(r, c)) return true;
        return false;
    };

    struct Candidate {
        bool valid = false;
        bool forward = true;            // true: arco da pa a pb nel verso dell'anello
        double score = 0;
        double to = 0;                  // posizione finale dell'arco
        std::vector<size_t> arc;        // vertici dell'arco in ordine (estremi inclusi)
        size_t core_begin = 0, core_end = 0;   // vertici effettivamente sostituiti: arc[core_begin, core_end)
    };

    auto evaluate = [&](double from, double to, bool forward) {
        Candidate c;
        c.forward = forward;
        c.to = to;
        double d = to - from;
        if (d < 0) d += dm;
        if (d <= 0) return c;                           // estremi coincidenti: arco ambiguo
        const double alen = arc_length(ring, from, to);
        if (alen > 3.0 * run_len + 4.0 * tol_) return c; // arco troppo lungo per corrispondere al run

        for (size_t k = 0; k < m; ++k) {
            const size_t v = (static_cast<size_t>(std::ceil(from)) + k) % m;
            const double dv = cyc(from, v);
            if (dv <= d) c.arc.push_back(v);            // estremi inclusi
        }
        std::sort(c.arc.begin(), c.arc.end(), [&](size_t a, size_t b) { return cyc(from, a) < cyc(from, b); });

        // Vertici bloccati (inseriti da un'altra linea) agli estremi dell'arco: restano
        // nell'anello e il nuovo tratto si collega a loro (linee che non condividono
        // esattamente il nodo). Un vertice bloccato all'interno invece invalida l'arco.
        size_t b = 0, e = c.arc.size();
        while (b < e && locked[c.arc[b]] && !in_run(ring[c.arc[b]])) ++b;
        while (e > b && locked[c.arc[e - 1]] && !in_run(ring[c.arc[e - 1]])) --e;
        for (size_t i = b; i < e; ++i) {
            const size_t v = c.arc[i];
            if (locked[v] && !in_run(ring[v])) return c;
            if (!within(run_geom.prep, ring[v].x, ring[v].y)) return c;
        }
        c.core_begin = b;
        c.core_end = e;
        c.valid = true;
        c.score = std::fabs(alen - run_len);
        return c;
    };

    const Candidate fwd = evaluate(pa.pos, pb.pos, true);
    const Candidate bwd = evaluate(pb.pos, pa.pos, false);
    const Candidate* best = nullptr;
    if (fwd.valid) best = &fwd;
    if (bwd.valid && (!best || bwd.score < best->score)) best = &bwd;
    if (!best) { ++stats.stretches_rejected; return false; }

    // Q: vertici del run nel verso dell'anello.
    std::vector<Coord> q = run;
    if (!best->forward) std::reverse(q.begin(), q.end());

    // Vertici mantenuti, in ordine a partire da quello che segue il tratto sostituito:
    // kept.front() segue q.back(), kept.back() precede q.front().
    std::vector<char> replaced(m, 0);
    for (size_t i = best->core_begin; i < best->core_end; ++i) replaced[best->arc[i]] = 1;
    size_t start;
    if (best->core_end > 0) start = (best->arc[best->core_end - 1] + 1) % m;
    else start = (static_cast<size_t>(std::floor(best->to)) + 1) % m;
    std::vector<size_t> kept;
    kept.reserve(m);
    for (size_t k = 0; k < m; ++k) {
        const size_t v = (start + k) % m;
        if (!replaced[v]) kept.push_back(v);
    }

    // Assorbimento dei vertici adiacenti agli estremi ed entro tolleranza.
    size_t kb = 0, ke = kept.size();
    auto absorbable = [&](size_t v, const Coord& end) {
        if (same_xy(ring[v], end)) return true;
        return !locked[v] && dist2(ring[v], end) <= tol_ * tol_;
    };
    while (ke - kb > 1 && absorbable(kept[kb], q.back())) ++kb;
    while (ke - kb > 1 && absorbable(kept[ke - 1], q.front())) --ke;

    std::vector<Coord> out;
    std::vector<char> out_locked;
    out.reserve((ke - kb) + q.size());
    for (size_t i = kb; i < ke; ++i) { out.push_back(ring[kept[i]]); out_locked.push_back(locked[kept[i]]); }
    for (const auto& c : q) { out.push_back(c); out_locked.push_back(1); }
    remove_consecutive_duplicates(out, out_locked);
    if (out.size() < 3) { ++stats.stretches_rejected; return false; }

    ring.swap(out);
    locked.swap(out_locked);
    ++stats.stretches_replaced;
    stats.vertices_inserted += q.size();
    return true;
}

bool LineSnapper::snap_ring(std::vector<Coord>& closed_ring, const std::vector<size_t>& candidates, SnapStats& stats) {
    if (closed_ring.size() < 4) return false;
    std::vector<Coord> ring(closed_ring.begin(), closed_ring.end() - 1);   // anello aperto
    std::vector<char> locked(ring.size(), 0);
    remove_consecutive_duplicates(ring, locked);
    if (ring.size() < 3) return false;
    const double orig_area = signed_area2(ring);

    double rminx = ring[0].x, rmaxx = ring[0].x, rminy = ring[0].y, rmaxy = ring[0].y;
    for (const auto& c : ring) {
        rminx = std::min(rminx, c.x); rmaxx = std::max(rmaxx, c.x);
        rminy = std::min(rminy, c.y); rmaxy = std::max(rmaxy, c.y);
    }

    bool changed = false;
    for (size_t li : candidates) {
        const SnapLine& line = lines_[li];
        if (line.minx > rmaxx + tol_ || line.maxx < rminx - tol_ || line.miny > rmaxy + tol_ || line.maxy < rminy - tol_)
            continue;
        const std::vector<Coord>& L = line.pts;
        const size_t n = L.size();

        PreparedHolder ring_geom(ctx_, make_linestring(ring, true));

        // 1. vertici della linea vicini all'anello
        std::vector<char> near_v(n, 0);
        bool any = false;
        for (size_t k = 0; k < n; ++k) { near_v[k] = within(ring_geom.prep, L[k].x, L[k].y); any = any || near_v[k]; }
        if (!any) continue;

        // 2. segmenti della linea interamente entro tolleranza (campionati)
        std::vector<char> seg_ok(n - 1, 0);
        for (size_t k = 0; k + 1 < n; ++k) {
            if (!near_v[k] || !near_v[k + 1]) continue;
            const double len = std::sqrt(dist2(L[k], L[k + 1]));
            const int samples = std::clamp(static_cast<int>(std::ceil(len / tol_)), 1, 64);
            bool ok = true;
            for (int s = 1; s <= samples && ok; ++s) {
                const double t = double(s) / double(samples + 1);
                ok = within(ring_geom.prep, L[k].x + t * (L[k + 1].x - L[k].x), L[k].y + t * (L[k + 1].y - L[k].y));
            }
            seg_ok[k] = ok;
        }

        // Caso speciale: linea chiusa che ricalca tutto l'anello
        const bool closed_line = n >= 4 && same_xy(L.front(), L.back());
        if (closed_line && std::all_of(seg_ok.begin(), seg_ok.end(), [](char c) { return c != 0; })) {
            PreparedHolder line_geom(ctx_, make_linestring(L, false));
            bool all_ring_near = true;
            for (const auto& c : ring) if (!within(line_geom.prep, c.x, c.y)) { all_ring_near = false; break; }
            if (all_ring_near) {
                std::vector<Coord> nr(L.begin(), L.end() - 1);
                if ((signed_area2(nr) > 0) != (orig_area > 0)) std::reverse(nr.begin(), nr.end());
                ring.swap(nr);
                locked.assign(ring.size(), 1);
                ++stats.stretches_replaced;
                stats.vertices_inserted += ring.size();
                changed = true;
                continue;
            }
        }

        // 3-4. run massimali di segmenti validi
        size_t k = 0;
        while (k + 1 < n) {
            if (!seg_ok[k]) { ++k; continue; }
            size_t j = k;
            while (j + 1 < n && seg_ok[j]) ++j;          // run dal vertice k al vertice j
            std::vector<Coord> run(L.begin() + static_cast<std::ptrdiff_t>(k), L.begin() + static_cast<std::ptrdiff_t>(j) + 1);
            if (apply_run(ring, locked, run, stats)) changed = true;
            k = j;
        }
    }

    if (!changed) return false;
    // Orientamento originale preservato (la sostituzione di un tratto non dovrebbe invertirlo).
    if ((signed_area2(ring) > 0) != (orig_area > 0)) std::reverse(ring.begin(), ring.end());
    ring.push_back(ring.front());
    closed_ring.swap(ring);
    ++stats.rings_changed;
    return true;
}

GEOSGeometry* LineSnapper::snap(const GEOSGeometry* polygonal, SnapStats& stats) {
    if (!polygonal || GEOSisEmpty_r(ctx_, polygonal) == 1) return nullptr;
    const int type = GEOSGeomTypeId_r(ctx_, polygonal);
    if (type != GEOS_POLYGON && type != GEOS_MULTIPOLYGON) return nullptr;
    const bool has_z = GEOSHasZ_r(ctx_, polygonal) == 1;

    // Envelope del poligono allargato della tolleranza -> linee candidate
    double minx, miny, maxx, maxy;
    if (!GEOSGeom_getXMin_r(ctx_, polygonal, &minx) || !GEOSGeom_getYMin_r(ctx_, polygonal, &miny) ||
        !GEOSGeom_getXMax_r(ctx_, polygonal, &maxx) || !GEOSGeom_getYMax_r(ctx_, polygonal, &maxy))
        return nullptr;
    const std::vector<size_t> cands = query(minx - tol_, miny - tol_, maxx + tol_, maxy + tol_);
    if (cands.empty()) return nullptr;

    // Anelli di ogni poligono: [0] esterno, [1..] buchi
    std::vector<std::vector<std::vector<Coord>>> polys;
    const int np = GEOSGetNumGeometries_r(ctx_, polygonal);
    bool changed = false;
    for (int i = 0; i < np; ++i) {
        const GEOSGeometry* poly = GEOSGetGeometryN_r(ctx_, polygonal, i);
        if (GEOSisEmpty_r(ctx_, poly) == 1) continue;
        std::vector<std::vector<Coord>> rings;
        rings.push_back(read_seq(ctx_, GEOSGeom_getCoordSeq_r(ctx_, GEOSGetExteriorRing_r(ctx_, poly))));
        const int nh = GEOSGetNumInteriorRings_r(ctx_, poly);
        for (int h = 0; h < nh; ++h)
            rings.push_back(read_seq(ctx_, GEOSGeom_getCoordSeq_r(ctx_, GEOSGetInteriorRingN_r(ctx_, poly, h))));
        for (auto& r : rings)
            if (snap_ring(r, cands, stats)) changed = true;
        polys.push_back(std::move(rings));
    }
    if (!changed) return nullptr;

    // Ricostruzione della geometria
    std::vector<GEOSGeometry*> out;
    try {
        for (auto& rings : polys) {
            GEOSGeometry* shell = GEOSGeom_createLinearRing_r(ctx_, make_seq(ctx_, rings[0], true, has_z));
            if (!shell) throw std::runtime_error("GEOS: impossibile creare l'anello esterno");
            std::vector<GEOSGeometry*> holes;
            for (size_t h = 1; h < rings.size(); ++h) {
                GEOSGeometry* hr = GEOSGeom_createLinearRing_r(ctx_, make_seq(ctx_, rings[h], true, has_z));
                if (!hr) {
                    for (auto* x : holes) GEOSGeom_destroy_r(ctx_, x);
                    GEOSGeom_destroy_r(ctx_, shell);
                    throw std::runtime_error("GEOS: impossibile creare un buco");
                }
                holes.push_back(hr);
            }
            GEOSGeometry* p = GEOSGeom_createPolygon_r(ctx_, shell, holes.empty() ? nullptr : holes.data(), static_cast<unsigned>(holes.size()));
            if (!p) throw std::runtime_error("GEOS: impossibile creare il poligono");
            out.push_back(p);
        }
    }
    catch (...) {
        for (auto* g : out) GEOSGeom_destroy_r(ctx_, g);
        throw;
    }
    if (type == GEOS_POLYGON && out.size() == 1) return out[0];
    GEOSGeometry* mp = GEOSGeom_createCollection_r(ctx_, GEOS_MULTIPOLYGON, out.data(), static_cast<unsigned>(out.size()));
    if (!mp) {
        for (auto* g : out) GEOSGeom_destroy_r(ctx_, g);
        throw std::runtime_error("GEOS: impossibile creare il multipoligono");
    }
    return mp;
}

} // namespace geometron::algo
