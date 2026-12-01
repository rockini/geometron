#include "river_flow.h"

#include "../core/geos_context.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <numeric>
#include <stdexcept>
#include <string>
#include <unordered_map>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace geometron::algo {

namespace {

double line_length(const std::vector<Coord>& p) {
    double l = 0;
    for (size_t i = 0; i + 1 < p.size(); ++i) l += std::hypot(p[i + 1].x - p[i].x, p[i + 1].y - p[i].y);
    return l;
}

// Punti a distanza (k + 0.5) * L / n lungo la linea, k = 0..n-1.
void sample_line(const std::vector<Coord>& p, double len, size_t n, std::vector<Coord>& out) {
    if (n == 0 || p.size() < 2) return;
    const double d = len / double(n);
    size_t seg = 0;
    double seg_start = 0;       // ascissa curvilinea di p[seg]
    double seg_len = std::hypot(p[1].x - p[0].x, p[1].y - p[0].y);
    for (size_t k = 0; k < n; ++k) {
        const double s = (double(k) + 0.5) * d;
        while (seg + 2 < p.size() && s > seg_start + seg_len) {
            seg_start += seg_len;
            ++seg;
            seg_len = std::hypot(p[seg + 1].x - p[seg].x, p[seg + 1].y - p[seg].y);
        }
        const double t = seg_len > 0 ? std::clamp((s - seg_start) / seg_len, 0.0, 1.0) : 0.0;
        out.push_back(Coord{ p[seg].x + t * (p[seg + 1].x - p[seg].x), p[seg].y + t * (p[seg + 1].y - p[seg].y), 0 });
    }
}

struct XYHash {
    size_t operator()(const std::pair<double, double>& k) const {
        uint64_t a, b;
        std::memcpy(&a, &k.first, 8);
        std::memcpy(&b, &k.second, 8);
        return static_cast<size_t>(a * 0x9E3779B97F4A7C15ULL ^ (b + 0x7F4A7C159E3779B9ULL + (a << 6) + (a >> 2)));
    }
};

// Punto in un anello (pari/dispari).
bool point_in_ring(const std::vector<Coord>& r, double x, double y) {
    bool in = false;
    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
        if (((r[i].y > y) != (r[j].y > y)) && (x < (r[j].x - r[i].x) * (y - r[i].y) / (r[j].y - r[i].y) + r[i].x)) in = !in;
    }
    return in;
}

std::vector<Coord> ring_coords(GEOSContextHandle_t ctx, const GEOSGeometry* poly) {
    std::vector<Coord> out;
    const GEOSGeometry* ring = GEOSGetExteriorRing_r(ctx, poly);
    if (!ring) return out;
    const GEOSCoordSequence* seq = GEOSGeom_getCoordSeq_r(ctx, ring);
    unsigned int n = 0;
    GEOSCoordSeq_getSize_r(ctx, seq, &n);
    out.resize(n);
    for (unsigned int i = 0; i < n; ++i) GEOSCoordSeq_getXY_r(ctx, seq, i, &out[i].x, &out[i].y);
    return out;
}

} // namespace

// ------------------------------------------------------------------- bacini

CatchmentResult compute_catchments(GEOSContextHandle_t ctx, const std::vector<SnapLine>& lines, const GEOSGeometry* region,
                                   const CatchmentOptions& opt, const StepProgress& progress,
                                   const std::function<bool()>& cancelled) {
    CatchmentResult res;
    res.area.assign(lines.size(), 0.0);
    if (opt.want_cells) res.cells.assign(lines.size(), nullptr);
    if (!region || GEOSisEmpty_r(ctx, region) == 1) throw std::runtime_error("area di studio vuota");
    GEOSArea_r(ctx, region, &res.region_area);
    if (lines.empty()) return res;

    // 1. Campionamento delle linee
    std::vector<double> len(lines.size());
    double total = 0;
    for (size_t i = 0; i < lines.size(); ++i) total += (len[i] = line_length(lines[i].pts));
    double step = opt.step;
    if (!(step > 0)) step = total / double(std::max<size_t>(opt.auto_target_points, 1));
    if (!(step > 0)) throw std::runtime_error("linee di lunghezza nulla");
    res.step = step;

    std::vector<Coord> pts;
    std::vector<uint32_t> owner;                    // linea di ogni punto
    std::unordered_map<std::pair<double, double>, uint32_t, XYHash> seen;
    for (size_t i = 0; i < lines.size(); ++i) {
        const size_t n = std::max<size_t>(1, static_cast<size_t>(std::ceil(len[i] / step)));
        std::vector<Coord> s;
        s.reserve(n);
        sample_line(lines[i].pts, len[i], n, s);
        for (const auto& c : s) {
            // Punti identici (linee sovrapposte): il Voronoi li fonderebbe, si tiene il primo.
            if (!seen.emplace(std::make_pair(c.x, c.y), static_cast<uint32_t>(pts.size())).second) continue;
            pts.push_back(c);
            owner.push_back(static_cast<uint32_t>(i));
        }
    }
    seen.clear();
    res.points = pts.size();
    if (cancelled && cancelled()) throw std::runtime_error("operazione annullata");

    // 2. Voronoi dei punti, esteso a tutta l'area di studio
    double rx0, ry0, rx1, ry1;
    GEOSGeom_getXMin_r(ctx, region, &rx0); GEOSGeom_getYMin_r(ctx, region, &ry0);
    GEOSGeom_getXMax_r(ctx, region, &rx1); GEOSGeom_getYMax_r(ctx, region, &ry1);
    for (const auto& c : pts) {
        rx0 = std::min(rx0, c.x); ry0 = std::min(ry0, c.y);
        rx1 = std::max(rx1, c.x); ry1 = std::max(ry1, c.y);
    }
    const double margin = std::max(rx1 - rx0, ry1 - ry0) * 0.05 + 1.0;
    GeomPtr env = make_geom(ctx, GEOSGeom_createRectangle_r(ctx, rx0 - margin, ry0 - margin, rx1 + margin, ry1 + margin));

    GEOSGeometry* cells_coll = nullptr;
    int flags = 0;
    {
        if (progress) progress("voronoi", 0, 1);
        std::vector<GEOSGeometry*> gp(pts.size());
        for (size_t i = 0; i < pts.size(); ++i) gp[i] = GEOSGeom_createPointFromXY_r(ctx, pts[i].x, pts[i].y);
        GeomPtr mp = make_geom(ctx, GEOSGeom_createCollection_r(ctx, GEOS_MULTIPOINT, gp.data(), static_cast<unsigned int>(gp.size())));
        if (!mp) throw std::runtime_error("creazione dei punti di campionamento fallita");
    #if GEOS_VERSION_MAJOR > 3 || (GEOS_VERSION_MAJOR == 3 && GEOS_VERSION_MINOR >= 12)
        // GEOS_VORONOI_PRESERVE_ORDER (= 2): cella i <-> punto i. L'enum non e' visibile con
        // GEOS_USE_ONLY_R_API; prima della 3.12 il parametro era "onlyEdges", da qui il controllo di versione.
        flags = 2;
#endif
        cells_coll = GEOSVoronoiDiagram_r(ctx, mp.get(), env.get(), 0.0, flags);
        if (!cells_coll && flags) { flags = 0; cells_coll = GEOSVoronoiDiagram_r(ctx, mp.get(), env.get(), 0.0, 0); }
        if (!cells_coll) throw std::runtime_error("calcolo del diagramma di Voronoi fallito");
        if (progress) progress("voronoi", 1, 1);
    }
    GeomPtr cells_holder = make_geom(ctx, cells_coll);
    const int ncells = GEOSGetNumGeometries_r(ctx, cells_coll);

    // Associazione cella -> punto. Con PRESERVE_ORDER e' diretta; altrimenti (o se il
    // numero di celle non torna) si cerca il punto contenuto in ogni cella.
    std::vector<int64_t> cell_point(static_cast<size_t>(ncells), -1);
    bool direct = false;
#if GEOS_VERSION_MAJOR > 3 || (GEOS_VERSION_MAJOR == 3 && GEOS_VERSION_MINOR >= 12)
    direct = flags != 0 && static_cast<size_t>(ncells) == pts.size();
#endif
    if (direct) {
        for (int i = 0; i < ncells; ++i) cell_point[static_cast<size_t>(i)] = i;
    }
    else {
        std::vector<Box> pboxes(pts.size());
        for (size_t i = 0; i < pts.size(); ++i) pboxes[i] = Box{ pts[i].x, pts[i].y, pts[i].x, pts[i].y };
        BoxTree ptree(pboxes);
        for (int i = 0; i < ncells; ++i) {
            const GEOSGeometry* c = GEOSGetGeometryN_r(ctx, cells_coll, i);
            const std::vector<Coord> ring = ring_coords(ctx, c);
            if (ring.size() < 4) continue;
            Box b{ ring[0].x, ring[0].y, ring[0].x, ring[0].y };
            for (const auto& q : ring) b.include(Box{ q.x, q.y, q.x, q.y });
            ptree.query(b, [&](size_t k) {
                if (cell_point[static_cast<size_t>(i)] < 0 && point_in_ring(ring, pts[k].x, pts[k].y))
                    cell_point[static_cast<size_t>(i)] = static_cast<int64_t>(k);
            });
        }
    }

    // 3. Ritaglio delle celle sull'area (in parallelo, un contesto GEOS per thread)
    std::vector<double> cell_area(static_cast<size_t>(ncells), 0.0);
    std::vector<GEOSGeometry*> clipped(opt.want_cells ? static_cast<size_t>(ncells) : 0, nullptr);
    std::string fatal;
    std::atomic<size_t> done{ 0 };
    std::atomic<bool> stop{ false };

#pragma omp parallel
    {
        try {
            GeosContext tctx;
            // Ogni thread ha la propria copia preparata dell'area (le preparate non sono thread-safe).
            GeomPtr reg = make_geom(tctx, GEOSGeom_clone_r(tctx, region));
            const GEOSPreparedGeometry* prep = GEOSPrepare_r(tctx, reg.get());
#ifdef _OPENMP
            const bool reporter = omp_get_thread_num() == 0;
#else
            const bool reporter = true;
#endif
#pragma omp for schedule(dynamic, 64)
            for (int i = 0; i < ncells; ++i) {
                if (stop.load(std::memory_order_relaxed)) continue;
                const GEOSGeometry* c = GEOSGetGeometryN_r(tctx, cells_coll, i);
                GEOSGeometry* part = nullptr;
                double a = 0;
                if (GEOSPreparedContainsProperly_r(tctx, prep, c) == 1) {
                    GEOSArea_r(tctx, c, &a);
                    if (opt.want_cells) part = GEOSGeom_clone_r(tctx, c);
                }
                else if (GEOSPreparedIntersects_r(tctx, prep, c) == 1) {
                    part = GEOSIntersection_r(tctx, c, reg.get());
                    if (part) GEOSArea_r(tctx, part, &a);
                    if (part && !opt.want_cells) { GEOSGeom_destroy_r(tctx, part); part = nullptr; }
                }
                cell_area[static_cast<size_t>(i)] = a;
                if (opt.want_cells) clipped[static_cast<size_t>(i)] = part;
                const size_t d = ++done;
                if (reporter && (d & 1023) == 0) {
                    if (cancelled && cancelled()) stop = true;
                    if (progress) progress("ritaglio celle", d, static_cast<size_t>(ncells));
                }
            }
            GEOSPreparedGeom_destroy_r(tctx, prep);
        }
        catch (const std::exception& e) {
#pragma omp critical(geometron_flow_fatal)
            fatal = e.what();
            stop = true;
        }
    }
    if (progress) progress("ritaglio celle", static_cast<size_t>(ncells), static_cast<size_t>(ncells));
    auto free_clipped = [&]() { for (auto* g : clipped) if (g) GEOSGeom_destroy_r(ctx, g); };
    if (!fatal.empty()) { free_clipped(); throw std::runtime_error(fatal); }
    if (stop || (cancelled && cancelled())) { free_clipped(); throw std::runtime_error("operazione annullata"); }

    // 4. Somma per linea (in ordine: risultato deterministico)
    for (int i = 0; i < ncells; ++i) {
        const int64_t k = cell_point[static_cast<size_t>(i)];
        if (k < 0) continue;
        res.area[owner[static_cast<size_t>(k)]] += cell_area[static_cast<size_t>(i)];
        res.assigned_area += cell_area[static_cast<size_t>(i)];
    }

    // 5. (opzionale) Bacino di ogni linea = unione delle sue celle (copertura senza buchi)
    if (opt.want_cells) {
        std::vector<std::vector<GEOSGeometry*>> per_line(lines.size());
        for (int i = 0; i < ncells; ++i) {
            const int64_t k = cell_point[static_cast<size_t>(i)];
            GEOSGeometry*& g = clipped[static_cast<size_t>(i)];
            if (!g) continue;
            if (k < 0 || GEOSisEmpty_r(ctx, g) == 1) { GEOSGeom_destroy_r(ctx, g); g = nullptr; continue; }
            per_line[owner[static_cast<size_t>(k)]].push_back(g);
            g = nullptr;
        }
        const int nl = static_cast<int>(lines.size());
        done = 0;
#pragma omp parallel
        {
            GeosContext tctx;
#ifdef _OPENMP
            const bool reporter = omp_get_thread_num() == 0;
#else
            const bool reporter = true;
#endif
#pragma omp for schedule(dynamic, 16)
            for (int li = 0; li < nl; ++li) {
                auto& parts = per_line[static_cast<size_t>(li)];
                if (parts.empty()) continue;
                // Le parti possono essere multipoligoni (ritaglio): si appiattiscono.
                GEOSGeometry* coll = GEOSGeom_createCollection_r(tctx, GEOS_GEOMETRYCOLLECTION, parts.data(),
                                                                 static_cast<unsigned int>(parts.size()));
                parts.clear();
                GEOSGeometry* u = coll ? GEOSCoverageUnion_r(tctx, coll) : nullptr;
                if (!u && coll) u = GEOSUnaryUnion_r(tctx, coll);
                if (coll) GEOSGeom_destroy_r(tctx, coll);
                res.cells[static_cast<size_t>(li)] = u;
                const size_t d = ++done;
                if (reporter && progress && (d & 255) == 0) progress("unione celle", d, lines.size());
            }
        }
        if (progress) progress("unione celle", lines.size(), lines.size());
    }
    return res;
}

// ------------------------------------------------------------------ flusso

FlowResult accumulate_flow(const std::vector<SnapLine>& lines, const std::vector<double>& local_area, double node_tolerance) {
    FlowResult fr;
    const size_t ne = lines.size();
    fr.flow.assign(ne, 0.0);
    if (ne == 0) return fr;

    // Estremi: 2*e = inizio, 2*e+1 = fine
    std::vector<Coord> ends(2 * ne);
    for (size_t e = 0; e < ne; ++e) { ends[2 * e] = lines[e].pts.front(); ends[2 * e + 1] = lines[e].pts.back(); }

    // Union-find degli estremi coincidenti (o entro la tolleranza)
    std::vector<uint32_t> parent(ends.size());
    std::iota(parent.begin(), parent.end(), 0u);
    auto find = [&](uint32_t a) { while (parent[a] != a) { parent[a] = parent[parent[a]]; a = parent[a]; } return a; };
    auto unite = [&](uint32_t a, uint32_t b) { a = find(a); b = find(b); if (a != b) parent[std::max(a, b)] = std::min(a, b); };
    if (node_tolerance > 0) {
        std::vector<Box> boxes(ends.size());
        for (size_t i = 0; i < ends.size(); ++i) boxes[i] = Box{ ends[i].x, ends[i].y, ends[i].x, ends[i].y };
        BoxTree tree(boxes);
        for (size_t i = 0; i < ends.size(); ++i) {
            tree.query(boxes[i].expanded(node_tolerance), [&](size_t k) {
                if (k > i && std::hypot(ends[k].x - ends[i].x, ends[k].y - ends[i].y) <= node_tolerance)
                    unite(static_cast<uint32_t>(i), static_cast<uint32_t>(k));
            });
        }
    }
    else {
        std::unordered_map<std::pair<double, double>, uint32_t, XYHash> m;
        for (size_t i = 0; i < ends.size(); ++i) {
            auto it = m.emplace(std::make_pair(ends[i].x, ends[i].y), static_cast<uint32_t>(i));
            if (!it.second) unite(it.first->second, static_cast<uint32_t>(i));
        }
    }
    std::vector<uint32_t> node_of(ends.size());
    std::unordered_map<uint32_t, uint32_t> compact;
    for (size_t i = 0; i < ends.size(); ++i) {
        auto it = compact.emplace(find(static_cast<uint32_t>(i)), static_cast<uint32_t>(compact.size()));
        node_of[i] = it.first->second;
    }
    const size_t nn = compact.size();
    fr.nodes = nn;

    std::vector<std::vector<uint32_t>> out(nn), in(nn);
    for (size_t e = 0; e < ne; ++e) {
        const uint32_t a = node_of[2 * e], b = node_of[2 * e + 1];
        out[a].push_back(static_cast<uint32_t>(e));
        in[b].push_back(static_cast<uint32_t>(e));
    }
    for (size_t n = 0; n < nn; ++n) {
        if (in[n].empty()) ++fr.sources;
        if (out[n].empty()) ++fr.outlets;
        if (out[n].size() > 1) ++fr.bifurcations;
        if (in[n].size() > 1) ++fr.confluences;
    }

    // Ordine topologico (Kahn) sui nodi: un nodo e' pronto quando tutti gli archi entranti sono calcolati.
    std::vector<size_t> pending(nn);
    std::vector<double> inflow(nn, 0.0);
    std::vector<char> node_done(nn, 0), edge_done(ne, 0);
    std::deque<uint32_t> ready;
    for (size_t n = 0; n < nn; ++n) { pending[n] = in[n].size(); if (pending[n] == 0) ready.push_back(static_cast<uint32_t>(n)); }

    auto process = [&](uint32_t n) {
        node_done[n] = 1;
        const double share = out[n].empty() ? 0.0 : inflow[n] / double(out[n].size());
        for (uint32_t e : out[n]) {
            if (edge_done[e]) continue;
            edge_done[e] = 1;
            const double f = local_area[e] + share;
            fr.flow[e] = f;
            const uint32_t b = node_of[2 * e + 1];
            inflow[b] += f;
            if (pending[b] > 0 && --pending[b] == 0 && !node_done[b]) ready.push_back(b);
        }
    };
    for (;;) {
        while (!ready.empty()) { const uint32_t n = ready.front(); ready.pop_front(); if (!node_done[n]) process(n); }
        // Cicli: si sblocca il nodo non ancora calcolato con meno archi entranti mancanti
        // (a parita', indice minore) usando l'afflusso parziale.
        size_t best = nn;
        for (size_t n = 0; n < nn; ++n)
            if (!node_done[n] && (best == nn || pending[n] < pending[best])) best = n;
        if (best == nn) break;
        for (uint32_t e : in[best]) if (!edge_done[e]) ++fr.cyclic_edges;
        ready.push_back(static_cast<uint32_t>(best));
    }
    return fr;
}

} // namespace geometron::algo
