#include "line_snapper.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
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
    lo.reserve(r.size());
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

// Indice dei segmenti di una polilinea (aperta) o di un anello (chiuso).
// Risponde a "il punto e' entro tolleranza?" e "proiezione piu' vicina" in O(log n).
class SegmentIndex {
public:
    struct Projection {
        double pos = 0;     // segmento + parametro t in [0,1)
        double dist = -1;   // distanza (-1 = nessun segmento)
    };

    SegmentIndex(const std::vector<Coord>& pts, bool closed, double tol) : pts_(pts), closed_(closed), tol_(tol) {
        const size_t n = pts_.size();
        nseg_ = closed ? n : (n > 0 ? n - 1 : 0);
        std::vector<Box> boxes(nseg_);
        for (size_t k = 0; k < nseg_; ++k) {
            const Coord& a = pts_[k];
            const Coord& b = pts_[(k + 1) % n];
            boxes[k] = Box::of_segment(a.x, a.y, b.x, b.y);
        }
        tree_.build(boxes);
    }

    bool within(double x, double y) const {
        bool found = false;
        const double t2 = tol_ * tol_;
        const Box q{ x - tol_, y - tol_, x + tol_, y + tol_ };
        tree_.query(q, [&](size_t k) {
            if (!found && seg_dist2(k, x, y, nullptr) <= t2) found = true;
        });
        return found;
    }

    // Proiezione sul segmento piu' vicino. A parita' di distanza vince l'indice minore
    // (stesso risultato di una scansione lineare, quindi deterministico).
    Projection project(const Coord& p) const {
        Projection best;
        double bd = -1;
        size_t bk = 0;
        double bt = 0;
        auto consider = [&](size_t k) {
            double t;
            const double d = seg_dist2(k, p.x, p.y, &t);
            if (bd < 0 || d < bd || (d == bd && k < bk)) { bd = d; bk = k; bt = t; }
        };
        const Box q{ p.x - tol_, p.y - tol_, p.x + tol_, p.y + tol_ };
        tree_.query(q, consider);
        if (bd < 0 || bd > tol_ * tol_)                     // nulla entro tolleranza: scansione completa
            for (size_t k = 0; k < nseg_; ++k) consider(k);
        if (bd < 0) return best;
        best.pos = double(bk) + bt;
        if (closed_ && best.pos >= double(nseg_)) best.pos -= double(nseg_);
        best.dist = std::sqrt(bd);
        return best;
    }

    Coord point_at(double pos) const {
        const size_t n = pts_.size();
        const size_t k = static_cast<size_t>(std::floor(pos)) % (closed_ ? n : nseg_);
        const double t = pos - std::floor(pos);
        const Coord& a = pts_[k];
        const Coord& b = pts_[(k + 1) % n];
        return Coord{ a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), 0 };
    }

private:
    double seg_dist2(size_t k, double x, double y, double* tout) const {
        const Coord& a = pts_[k];
        const Coord& b = pts_[(k + 1) % pts_.size()];
        const double dx = b.x - a.x, dy = b.y - a.y;
        const double len2 = dx * dx + dy * dy;
        double t = 0;
        if (len2 > 0) t = std::clamp(((x - a.x) * dx + (y - a.y) * dy) / len2, 0.0, 1.0);
        if (t >= 1.0 && closed_) t = 1.0;
        if (tout) *tout = t;
        const double qx = a.x + t * dx - x, qy = a.y + t * dy - y;
        return qx * qx + qy * qy;
    }

    const std::vector<Coord>& pts_;
    bool closed_;
    double tol_;
    size_t nseg_ = 0;
    BoxTree tree_;
};

// Lunghezza lungo l'anello (verso crescente) dalla posizione from alla posizione to.
double arc_length(const std::vector<Coord>& ring, double from, double to) {
    const size_t m = ring.size();
    const double dm = double(m);
    auto seg_len = [&](size_t k) { return std::sqrt(dist2(ring[k % m], ring[(k + 1) % m])); };
    double d = to - from;
    if (d < 0) d += dm;
    const size_t k0 = static_cast<size_t>(std::floor(from));
    const double t0 = from - std::floor(from);
    const double end = from + d;
    const size_t k1 = static_cast<size_t>(std::floor(end));
    const double t1 = end - std::floor(end);
    if (k0 == k1) return (t1 - t0) * seg_len(k0);
    double len = (1.0 - t0) * seg_len(k0);
    for (size_t k = k0 + 1; k < k1; ++k) len += seg_len(k);
    len += t1 * seg_len(k1);
    return len;
}

// Sostituisce un tratto dell'anello con il run. ring_idx deve indicizzare ring.
bool apply_run(std::vector<Coord>& ring, std::vector<char>& locked, const SegmentIndex& ring_idx,
               std::vector<Coord> run, double tol, SnapStats& stats) {
    const size_t m = ring.size();
    if (m < 3 || run.size() < 2) return false;
    const double dm = double(m);

    // Proiezioni dei vertici del run sull'anello. Dalle estremita' si tolgono i vertici
    // che "sforano" oltre la fine del tratto in comune (tipicamente una linea che prosegue
    // oltre un angolo del poligono): per questi vertici la proiezione sull'anello quasi non
    // avanza, mentre lungo un tratto in comune avanza circa quanto il segmento della linea.
    std::vector<SegmentIndex::Projection> proj(run.size());
    for (size_t i = 0; i < run.size(); ++i) proj[i] = ring_idx.project(run[i]);
    auto progress = [&](size_t i, size_t j) {          // avanzamento lungo l'anello tra le proiezioni
        double d = proj[j].pos - proj[i].pos;
        if (d < 0) d += dm;
        return d <= dm / 2 ? arc_length(ring, proj[i].pos, proj[j].pos) : arc_length(ring, proj[j].pos, proj[i].pos);
    };
    // Un vertice finale "sfora" se la sua proiezione quasi non avanza rispetto al vicino,
    // oppure se cade all'interno di un segmento dell'anello con direzione molto diversa
    // (> 60 gradi) da quella del segmento della linea: e' il caso di una linea che prosegue
    // oltre un angolo del poligono e si proietta sul lato successivo.
    auto overshoots = [&](size_t inner, size_t outer) {
        const double seg = std::sqrt(dist2(run[inner], run[outer]));
        if (seg <= 0) return true;
        if (progress(inner, outer) < 0.5 * seg) return true;
        const double pos = proj[outer].pos;
        const size_t k = static_cast<size_t>(std::floor(pos)) % m;
        const double t = pos - std::floor(pos);
        if (t > 1e-9 && t < 1.0 - 1e-9) {
            const Coord& a = ring[k];
            const Coord& c = ring[(k + 1) % m];
            const double rx = c.x - a.x, ry = c.y - a.y;
            const double rl = std::sqrt(rx * rx + ry * ry);
            const double lx = run[outer].x - run[inner].x, ly = run[outer].y - run[inner].y;
            // ...ma solo se il vertice interno puo' fare da nodo d'angolo, cioe' e' entro
            // tolleranza da un estremo di quel segmento (altrimenti il vertice finale e'
            // l'unico rappresentante dell'angolo e va tenuto).
            const bool inner_at_corner = dist2(run[inner], a) <= tol * tol || dist2(run[inner], c) <= tol * tol;
            if (rl > 0 && inner_at_corner && std::fabs(rx * lx + ry * ly) < 0.5 * rl * seg) return true;
        }
        return false;
    };
    size_t b = 0, e = run.size();
    while (e - b >= 2 && overshoots(e - 2, e - 1)) --e;
    while (e - b >= 2 && overshoots(b + 1, b)) ++b;
    if (e - b < 2) { ++stats.stretches_rejected; return false; }
    if (b > 0 || e < run.size()) {
        run = std::vector<Coord>(run.begin() + static_cast<std::ptrdiff_t>(b), run.begin() + static_cast<std::ptrdiff_t>(e));
        proj = std::vector<SegmentIndex::Projection>(proj.begin() + static_cast<std::ptrdiff_t>(b), proj.begin() + static_cast<std::ptrdiff_t>(e));
    }
    const SegmentIndex::Projection pa = proj.front();
    const SegmentIndex::Projection pb = proj.back();
    if (pa.dist < 0 || pb.dist < 0) { ++stats.stretches_rejected; return false; }

    const double run_len = polyline_length(run);
    const SegmentIndex run_idx(run, false, tol);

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

        // Vertici dell'arco (estremi inclusi), visitati in ordine: costo O(lunghezza arco).
        const size_t first = static_cast<size_t>(std::ceil(from)) % m;
        for (size_t k = 0; k < m; ++k) {
            const size_t v = (first + k) % m;
            const double dv = cyc(from, v);
            if (dv > d) break;
            c.arc.push_back(v);
        }

        // Vertici bloccati (inseriti da un'altra linea):
        //  - se sono entro 2 x tolleranza da un estremo del run (il nodo dove le due linee si
        //    incontrano, es. un vertice della prima linea che sfora oltre l'angolo) possono
        //    essere sostituiti;
        //  - altrimenti, se stanno agli estremi dell'arco restano nell'anello e il nuovo
        //    tratto si collega a loro (linee che non condividono esattamente il nodo);
        //  - un vertice bloccato non sostituibile all'interno dell'arco lo invalida.
        auto blocking = [&](size_t v) {
            if (!locked[v] || in_run(ring[v])) return false;
            const double t2 = 4.0 * tol * tol;     // entro 2 x tolleranza dal nodo
            return !(dist2(ring[v], run.front()) <= t2 || dist2(ring[v], run.back()) <= t2);
        };
        size_t ab = 0, ae = c.arc.size();
        while (ab < ae && blocking(c.arc[ab])) ++ab;
        while (ae > ab && blocking(c.arc[ae - 1])) --ae;
        for (size_t i = ab; i < ae; ++i) {
            const size_t v = c.arc[i];
            if (blocking(v)) return c;
            if (!run_idx.within(ring[v].x, ring[v].y)) return c;   // vale anche per i bloccati sostituibili
        }
        c.core_begin = ab;
        c.core_end = ae;
        c.valid = true;
        c.score = std::fabs(arc_length(ring, from, to) - run_len);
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
        return !locked[v] && dist2(ring[v], end) <= tol * tol;
    };
    while (ke - kb > 1 && absorbable(kept[kb], q.back())) ++kb;
    while (ke - kb > 1 && absorbable(kept[ke - 1], q.front())) --ke;

    std::vector<Coord> out;
    std::vector<char> out_locked;
    out.reserve((ke - kb) + q.size());
    out_locked.reserve((ke - kb) + q.size());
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
            clean.reserve(sl.pts.size());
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

// ----------------------------------------------------------------- LineIndex

LineIndex::LineIndex(std::vector<SnapLine> lines, double tolerance) : lines_(std::move(lines)), tol_(tolerance) {
    if (!(tol_ > 0)) throw std::invalid_argument("la tolleranza deve essere positiva");
    std::vector<Box> boxes;
    for (size_t li = 0; li < lines_.size(); ++li) {
        const auto& p = lines_[li].pts;
        for (size_t first = 0; first + 1 < p.size(); first += kChunkSegments) {
            const size_t last = std::min(p.size() - 1, first + kChunkSegments);
            Box b{ p[first].x, p[first].y, p[first].x, p[first].y };
            for (size_t k = first + 1; k <= last; ++k) b.include(Box{ p[k].x, p[k].y, p[k].x, p[k].y });
            boxes.push_back(b.expanded(tol_));
            chunks_.push_back(Chunk{ li, first, last });
        }
    }
    tree_.build(boxes);
}

std::vector<LineIndex::Hit> LineIndex::query(const Box& box) const {
    std::vector<size_t> ids;
    tree_.query(box, [&](size_t i) { ids.push_back(i); });
    std::sort(ids.begin(), ids.end());      // i pezzi sono creati in ordine (linea, vertice)
    std::vector<Hit> hits;
    for (size_t i : ids) {
        const Chunk& c = chunks_[i];
        if (!hits.empty() && hits.back().line == c.line && hits.back().last >= c.first) hits.back().last = c.last;
        else hits.push_back(Hit{ c.line, c.first, c.last });
    }
    return hits;
}

// --------------------------------------------------------------- LineSnapper

LineSnapper::LineSnapper(GEOSContextHandle_t ctx, const LineIndex& index)
    : ctx_(ctx), index_(index), tol_(index.tolerance()) {}

bool LineSnapper::snap_ring(std::vector<Coord>& closed_ring, SnapStats& stats) {
    if (closed_ring.size() < 4) return false;
    std::vector<Coord> ring(closed_ring.begin(), closed_ring.end() - 1);   // anello aperto
    std::vector<char> locked(ring.size(), 0);
    remove_consecutive_duplicates(ring, locked);
    if (ring.size() < 3) return false;
    const double orig_area = signed_area2(ring);

    Box rbox{ ring[0].x, ring[0].y, ring[0].x, ring[0].y };
    for (const auto& c : ring) rbox.include(Box{ c.x, c.y, c.x, c.y });
    const std::vector<LineIndex::Hit> hits = index_.query(rbox.expanded(tol_));
    if (hits.empty()) return false;

    const auto& lines = index_.lines();
    bool changed = false;
    std::unique_ptr<SegmentIndex> ring_idx(new SegmentIndex(ring, true, tol_));

    size_t h = 0;
    while (h < hits.size()) {
        const size_t li = hits[h].line;
        size_t h_end = h;
        while (h_end < hits.size() && hits[h_end].line == li) ++h_end;
        const std::vector<Coord>& L = lines[li].pts;
        const size_t n = L.size();

        // 1. vertici della linea vicini all'anello (solo nei pezzi candidati)
        std::vector<char> near_v(n, 0);
        bool any = false;
        for (size_t k = h; k < h_end; ++k)
            for (size_t v = hits[k].first; v <= hits[k].last; ++v)
                if (!near_v[v] && rbox.expanded(tol_).intersects(Box{ L[v].x, L[v].y, L[v].x, L[v].y }) &&
                    ring_idx->within(L[v].x, L[v].y)) { near_v[v] = 1; any = true; }
        if (!any) { h = h_end; continue; }

        // 2. segmenti della linea interamente entro tolleranza (campionati)
        std::vector<char> seg_ok(n - 1, 0);
        bool all_ok = true;
        for (size_t k = 0; k + 1 < n; ++k) {
            if (!near_v[k] || !near_v[k + 1]) { all_ok = false; continue; }
            const double len = std::sqrt(dist2(L[k], L[k + 1]));
            const int samples = std::clamp(static_cast<int>(std::ceil(len / tol_)), 1, 64);
            bool ok = true;
            for (int s = 1; s <= samples && ok; ++s) {
                const double t = double(s) / double(samples + 1);
                ok = ring_idx->within(L[k].x + t * (L[k + 1].x - L[k].x), L[k].y + t * (L[k + 1].y - L[k].y));
            }
            seg_ok[k] = ok;
            all_ok = all_ok && ok;
        }

        // Caso speciale: linea chiusa che ricalca tutto l'anello
        const bool closed_line = n >= 4 && same_xy(L.front(), L.back());
        if (closed_line && all_ok) {
            const SegmentIndex line_idx(L, false, tol_);
            bool all_ring_near = true;
            for (const auto& c : ring) if (!line_idx.within(c.x, c.y)) { all_ring_near = false; break; }
            if (all_ring_near) {
                std::vector<Coord> nr(L.begin(), L.end() - 1);
                if ((signed_area2(nr) > 0) != (orig_area > 0)) std::reverse(nr.begin(), nr.end());
                ring.swap(nr);
                locked.assign(ring.size(), 1);
                ring_idx.reset(new SegmentIndex(ring, true, tol_));
                ++stats.stretches_replaced;
                stats.vertices_inserted += ring.size();
                changed = true;
                h = h_end;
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
            if (apply_run(ring, locked, *ring_idx, std::move(run), tol_, stats)) {
                changed = true;
                ring_idx.reset(new SegmentIndex(ring, true, tol_));    // l'anello e' cambiato
            }
            k = j;
        }
        h = h_end;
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

    // Envelope del poligono allargato della tolleranza: se nessuna linea e' vicina, si esce subito.
    double minx, miny, maxx, maxy;
    if (!GEOSGeom_getXMin_r(ctx_, polygonal, &minx) || !GEOSGeom_getYMin_r(ctx_, polygonal, &miny) ||
        !GEOSGeom_getXMax_r(ctx_, polygonal, &maxx) || !GEOSGeom_getYMax_r(ctx_, polygonal, &maxy))
        return nullptr;
    if (index_.query(Box{ minx, miny, maxx, maxy }.expanded(tol_)).empty()) return nullptr;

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
        for (int hh = 0; hh < nh; ++hh)
            rings.push_back(read_seq(ctx_, GEOSGeom_getCoordSeq_r(ctx_, GEOSGetInteriorRingN_r(ctx_, poly, hh))));
        for (auto& r : rings)
            if (snap_ring(r, stats)) changed = true;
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
            for (size_t hh = 1; hh < rings.size(); ++hh) {
                GEOSGeometry* hr = GEOSGeom_createLinearRing_r(ctx_, make_seq(ctx_, rings[hh], true, has_z));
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
