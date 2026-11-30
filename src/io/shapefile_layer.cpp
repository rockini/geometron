#include "shapefile_layer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace geometron::io {

namespace {

[[noreturn]] void fail(const std::string& msg) { throw std::runtime_error(msg); }

// Coordinate di un anello/parte in forma interleaved (x,y[,z]).
struct Part {
    std::vector<double> buf;
    size_t n = 0;
    double area2 = 0;       // doppio dell'area con segno (positivo = antiorario)
    double minx = 0, miny = 0, maxx = 0, maxy = 0;

    double x(size_t i, int stride) const { return buf[i * stride]; }
    double y(size_t i, int stride) const { return buf[i * stride + 1]; }
};

Part extract_part(const ShpRecord& rec, size_t begin, size_t end, bool has_z) {
    Part p;
    const int stride = has_z ? 3 : 2;
    p.n = end - begin;
    p.buf.reserve(p.n * stride + stride);
    for (size_t i = begin; i < end; ++i) {
        p.buf.push_back(rec.points[i].x);
        p.buf.push_back(rec.points[i].y);
        if (has_z) p.buf.push_back(rec.z[i]);
    }
    return p;
}

void compute_ring_props(Part& p, int stride) {
    p.area2 = 0;
    p.minx = p.maxx = p.x(0, stride);
    p.miny = p.maxy = p.y(0, stride);
    for (size_t i = 0; i + 1 < p.n; ++i) {
        const double x0 = p.x(i, stride), y0 = p.y(i, stride);
        const double x1 = p.x(i + 1, stride), y1 = p.y(i + 1, stride);
        p.area2 += x0 * y1 - x1 * y0;
        p.minx = std::min(p.minx, x1); p.maxx = std::max(p.maxx, x1);
        p.miny = std::min(p.miny, y1); p.maxy = std::max(p.maxy, y1);
    }
}

// Ray casting: punto (px,py) dentro l'anello?
bool point_in_ring(const Part& r, int stride, double px, double py) {
    bool inside = false;
    for (size_t i = 0, j = r.n - 1; i < r.n; j = i++) {
        const double xi = r.x(i, stride), yi = r.y(i, stride);
        const double xj = r.x(j, stride), yj = r.y(j, stride);
        if (((yi > py) != (yj > py)) && (px < (xj - xi) * (py - yi) / (yj - yi) + xi))
            inside = !inside;
    }
    return inside;
}

GEOSCoordSequence* make_seq(GEOSContextHandle_t ctx, const std::vector<double>& buf, size_t n, bool has_z) {
    GEOSCoordSequence* s = GEOSCoordSeq_copyFromBuffer_r(ctx, buf.data(), static_cast<unsigned>(n), has_z ? 1 : 0, 0);
    if (!s) fail("GEOS: impossibile creare la sequenza di coordinate");
    return s;
}

GEOSGeometry* check(GEOSGeometry* g, const char* what) {
    if (!g) fail(std::string("GEOS: impossibile creare ") + what);
    return g;
}

GEOSGeometry* make_collection(GEOSContextHandle_t ctx, int type, std::vector<GEOSGeometry*>& parts) {
    GEOSGeometry* g = GEOSGeom_createCollection_r(ctx, type, parts.data(), static_cast<unsigned>(parts.size()));
    if (!g) {
        for (auto* p : parts) GEOSGeom_destroy_r(ctx, p);
        fail("GEOS: impossibile creare la collezione");
    }
    parts.clear();      // la proprieta' e' passata alla collezione
    return g;
}

GEOSGeometry* polygon_record_to_geos(GEOSContextHandle_t ctx, const ShpRecord& rec, bool has_z,
                                     std::vector<std::string>* warnings) {
    const int stride = has_z ? 3 : 2;
    std::vector<Part> rings;
    for (size_t k = 0; k < rec.parts.size(); ++k) {
        size_t b = rec.part_begin(k), e = rec.part_end(k);
        if (e <= b) continue;
        Part p = extract_part(rec, b, e, has_z);
        // Chiusura dell'anello se necessario
        if (p.x(0, stride) != p.x(p.n - 1, stride) || p.y(0, stride) != p.y(p.n - 1, stride)) {
            for (int c = 0; c < stride; ++c) p.buf.push_back(p.buf[c]);
            ++p.n;
        }
        if (p.n < 4) {
            if (warnings) warnings->push_back("anello con meno di 4 punti ignorato");
            continue;
        }
        compute_ring_props(p, stride);
        if (p.area2 == 0) {
            if (warnings) warnings->push_back("anello di area nulla ignorato");
            continue;
        }
        rings.push_back(std::move(p));
    }
    if (rings.empty()) return nullptr;

    // Esterni: orari (area < 0). Buchi: antiorari (area > 0).
    std::vector<size_t> shells, holes;
    for (size_t i = 0; i < rings.size(); ++i) (rings[i].area2 < 0 ? shells : holes).push_back(i);

    std::vector<std::vector<size_t>> shell_holes(rings.size());
    for (size_t h : holes) {
        const Part& hr = rings[h];
        std::ptrdiff_t best = -1;
        double best_area = 0;
        for (size_t s : shells) {
            const Part& sr = rings[s];
            if (hr.minx < sr.minx || hr.maxx > sr.maxx || hr.miny < sr.miny || hr.maxy > sr.maxy) continue;
            // Si prova con alcuni vertici del buco (il primo potrebbe stare sul bordo dell'esterno).
            bool inside = false;
            for (size_t v = 0; v + 1 < hr.n && v < 4 && !inside; ++v)
                inside = point_in_ring(sr, stride, hr.x(v, stride), hr.y(v, stride));
            if (!inside) continue;
            double a = std::fabs(sr.area2);
            if (best < 0 || a < best_area) { best = static_cast<std::ptrdiff_t>(s); best_area = a; }
        }
        if (best >= 0) shell_holes[static_cast<size_t>(best)].push_back(h);
        else {
            // Buco orfano: diventa un anello esterno (molti writer non rispettano l'orientamento).
            shells.push_back(h);
        }
    }

    std::vector<GEOSGeometry*> polys;
    try {
        for (size_t s : shells) {
            GEOSGeometry* shell = check(GEOSGeom_createLinearRing_r(ctx, make_seq(ctx, rings[s].buf, rings[s].n, has_z)), "anello");
            std::vector<GEOSGeometry*> hs;
            for (size_t h : shell_holes[s])
                hs.push_back(check(GEOSGeom_createLinearRing_r(ctx, make_seq(ctx, rings[h].buf, rings[h].n, has_z)), "anello"));
            GEOSGeometry* poly = GEOSGeom_createPolygon_r(ctx, shell, hs.empty() ? nullptr : hs.data(), static_cast<unsigned>(hs.size()));
            polys.push_back(check(poly, "poligono"));
        }
    }
    catch (...) {
        for (auto* p : polys) GEOSGeom_destroy_r(ctx, p);
        throw;
    }
    if (polys.size() == 1) return polys[0];
    return make_collection(ctx, GEOS_MULTIPOLYGON, polys);
}

// --- GEOS -> record

void append_seq(GEOSContextHandle_t ctx, const GEOSCoordSequence* seq, bool has_z, bool reverse, ShpRecord& rec) {
    unsigned n = 0;
    GEOSCoordSeq_getSize_r(ctx, seq, &n);
    const int stride = has_z ? 3 : 2;
    std::vector<double> buf(static_cast<size_t>(n) * stride);
    if (n && !GEOSCoordSeq_copyToBuffer_r(ctx, seq, buf.data(), has_z ? 1 : 0, 0))
        fail("GEOS: impossibile leggere le coordinate");
    for (unsigned k = 0; k < n; ++k) {
        unsigned i = reverse ? n - 1 - k : k;
        rec.points.push_back(Point2{ buf[i * stride], buf[i * stride + 1] });
        if (has_z) {
            double z = buf[i * stride + 2];
            rec.z.push_back(std::isfinite(z) ? z : 0.0);
        }
    }
}

void append_ring(GEOSContextHandle_t ctx, const GEOSGeometry* ring, bool has_z, bool want_cw, ShpRecord& rec) {
    const GEOSCoordSequence* seq = GEOSGeom_getCoordSeq_r(ctx, ring);
    if (!seq) fail("GEOS: anello senza coordinate");
    unsigned n = 0;
    GEOSCoordSeq_getSize_r(ctx, seq, &n);
    if (n < 4) return;
    char ccw = 0;
    if (!GEOSCoordSeq_isCCW_r(ctx, seq, &ccw)) fail("GEOS: impossibile determinare l'orientamento dell'anello");
    const bool is_cw = !ccw;
    rec.parts.push_back(static_cast<int32_t>(rec.points.size()));
    append_seq(ctx, seq, has_z, is_cw != want_cw, rec);
}

void append_polygon(GEOSContextHandle_t ctx, const GEOSGeometry* poly, bool has_z, ShpRecord& rec) {
    if (GEOSisEmpty_r(ctx, poly) == 1) return;
    append_ring(ctx, GEOSGetExteriorRing_r(ctx, poly), has_z, true, rec);       // esterno orario
    int nh = GEOSGetNumInteriorRings_r(ctx, poly);
    for (int i = 0; i < nh; ++i)
        append_ring(ctx, GEOSGetInteriorRingN_r(ctx, poly, i), has_z, false, rec);  // buchi antiorari
}

void append_line(GEOSContextHandle_t ctx, const GEOSGeometry* line, bool has_z, ShpRecord& rec) {
    if (GEOSisEmpty_r(ctx, line) == 1) return;
    rec.parts.push_back(static_cast<int32_t>(rec.points.size()));
    append_seq(ctx, GEOSGeom_getCoordSeq_r(ctx, line), has_z, false, rec);
}

void append_point(GEOSContextHandle_t ctx, const GEOSGeometry* pt, bool has_z, ShpRecord& rec) {
    if (GEOSisEmpty_r(ctx, pt) == 1) return;
    append_seq(ctx, GEOSGeom_getCoordSeq_r(ctx, pt), has_z, false, rec);
}

// Visita ricorsiva delle geometrie semplici di una (multi)geometria/collezione.
template <class F>
void for_each_simple(GEOSContextHandle_t ctx, const GEOSGeometry* g, F&& f) {
    int t = GEOSGeomTypeId_r(ctx, g);
    if (t == GEOS_MULTIPOINT || t == GEOS_MULTILINESTRING || t == GEOS_MULTIPOLYGON || t == GEOS_GEOMETRYCOLLECTION) {
        int n = GEOSGetNumGeometries_r(ctx, g);
        for (int i = 0; i < n; ++i) for_each_simple(ctx, GEOSGetGeometryN_r(ctx, g, i), f);
    }
    else f(t, g);
}

} // namespace

// ---------------------------------------------------------------- Layer

Layer::~Layer() { clear(); }

Layer::Layer(Layer&& o) noexcept
    : shape_type(o.shape_type), attributes(std::move(o.attributes)), prj(std::move(o.prj)), cpg(std::move(o.cpg)),
      warnings(std::move(o.warnings)), ctx_(o.ctx_), geoms_(std::move(o.geoms_)) {
    o.geoms_.clear();
}

Layer& Layer::operator=(Layer&& o) noexcept {
    if (this != &o) {
        clear();
        shape_type = o.shape_type;
        attributes = std::move(o.attributes);
        prj = std::move(o.prj);
        cpg = std::move(o.cpg);
        warnings = std::move(o.warnings);
        ctx_ = o.ctx_;
        geoms_ = std::move(o.geoms_);
        o.geoms_.clear();
    }
    return *this;
}

void Layer::clear() {
    for (auto* g : geoms_) if (g) GEOSGeom_destroy_r(ctx_, g);
    geoms_.clear();
}

void Layer::set_geometry(size_t i, GEOSGeometry* g) {
    if (geoms_[i] && geoms_[i] != g) GEOSGeom_destroy_r(ctx_, geoms_[i]);
    geoms_[i] = g;
}

size_t Layer::add_feature(GEOSGeometry* g) {
    geoms_.push_back(g);
    attributes.add_row();
    return geoms_.size() - 1;
}

void Layer::copy_attributes_from(const Layer& other) {
    attributes = other.attributes;
    prj = other.prj;
    cpg = other.cpg;
}

// ---------------------------------------------------------- conversioni

GEOSGeometry* record_to_geos(GEOSContextHandle_t ctx, const ShpRecord& rec, std::vector<std::string>* warnings) {
    const bool has_z = shape_has_z(rec.type) && rec.z.size() == rec.points.size();
    const int stride = has_z ? 3 : 2;

    switch (shape_family(rec.type)) {
    case ShapeFamily::Null:
        return nullptr;

    case ShapeFamily::Point: {
        if (rec.points.empty()) return nullptr;
        Part p = extract_part(rec, 0, 1, has_z);
        return check(GEOSGeom_createPoint_r(ctx, make_seq(ctx, p.buf, 1, has_z)), "punto");
    }

    case ShapeFamily::MultiPoint: {
        if (rec.points.empty()) return nullptr;
        std::vector<GEOSGeometry*> pts;
        for (size_t i = 0; i < rec.points.size(); ++i) {
            Part p = extract_part(rec, i, i + 1, has_z);
            pts.push_back(check(GEOSGeom_createPoint_r(ctx, make_seq(ctx, p.buf, 1, has_z)), "punto"));
        }
        return make_collection(ctx, GEOS_MULTIPOINT, pts);
    }

    case ShapeFamily::PolyLine: {
        std::vector<GEOSGeometry*> lines;
        for (size_t k = 0; k < rec.parts.size(); ++k) {
            size_t b = rec.part_begin(k), e = rec.part_end(k);
            if (e - b < 2) {
                if (warnings) warnings->push_back("parte lineare con meno di 2 punti ignorata");
                continue;
            }
            Part p = extract_part(rec, b, e, has_z);
            GEOSGeometry* ls = GEOSGeom_createLineString_r(ctx, make_seq(ctx, p.buf, p.n, has_z));
            if (!ls) { for (auto* l : lines) GEOSGeom_destroy_r(ctx, l); fail("GEOS: impossibile creare la linea"); }
            lines.push_back(ls);
        }
        if (lines.empty()) return nullptr;
        if (lines.size() == 1) return lines[0];
        return make_collection(ctx, GEOS_MULTILINESTRING, lines);
    }

    case ShapeFamily::Polygon:
        (void)stride;
        return polygon_record_to_geos(ctx, rec, has_z, warnings);

    default:
        fail(std::string("tipo di shape non supportato: ") + shape_type_name(rec.type));
    }
}

void geos_to_record(GEOSContextHandle_t ctx, const GEOSGeometry* g, ShapeType type, ShpRecord& rec) {
    rec.clear();
    if (!g || GEOSisEmpty_r(ctx, g) == 1) return;      // record Null
    const bool has_z = shape_has_z(type);
    const ShapeFamily fam = shape_family(type);
    bool mismatch = false;

    for_each_simple(ctx, g, [&](int t, const GEOSGeometry* s) {
        switch (fam) {
        case ShapeFamily::Polygon:
            if (t == GEOS_POLYGON) append_polygon(ctx, s, has_z, rec);
            else mismatch = true;
            break;
        case ShapeFamily::PolyLine:
            if (t == GEOS_LINESTRING || t == GEOS_LINEARRING) append_line(ctx, s, has_z, rec);
            else mismatch = true;
            break;
        case ShapeFamily::Point:
        case ShapeFamily::MultiPoint:
            if (t == GEOS_POINT) append_point(ctx, s, has_z, rec);
            else mismatch = true;
            break;
        default:
            mismatch = true;
        }
    });

    if (mismatch)
        fail(std::string("geometria ") + GEOSGeomType_r(ctx, g) + " non compatibile con il tipo " + shape_type_name(type));
    if (fam == ShapeFamily::Point && rec.points.size() > 1)
        fail("geometria multipunto non scrivibile in un layer Point");
    if (rec.points.empty()) { rec.clear(); return; }
    rec.type = type;
    if (fam == ShapeFamily::Point || fam == ShapeFamily::MultiPoint) rec.parts.clear();
}

// -------------------------------------------------------------- load/save

Layer load_shapefile(GEOSContextHandle_t ctx, const std::string& shp_path, const ProgressFn& progress) {
    Layer layer(ctx);
    ShpReader reader;
    reader.open(shp_path);
    layer.shape_type = reader.shape_type();
    if (!reader.used_index())
        layer.warnings.push_back("file .shx non trovato: offset ricostruiti dal .shp");
    if (shape_has_m(layer.shape_type) && !shape_has_z(layer.shape_type))
        layer.warnings.push_back("i valori M vengono ignorati");

    ShpRecord rec;
    const size_t n = reader.record_count();
    for (size_t i = 0; i < n; ++i) {
        reader.read(i, rec);
        if (rec.type != ShapeType::Null && shape_family(rec.type) != shape_family(layer.shape_type))
            fail("record " + std::to_string(i + 1) + " di tipo " + shape_type_name(rec.type) +
                 " in un file di tipo " + shape_type_name(layer.shape_type));
        std::vector<std::string> w;
        GEOSGeometry* g = record_to_geos(ctx, rec, &w);
        layer.push_geometry(g);
        for (auto& s : w) layer.warnings.push_back("record " + std::to_string(i + 1) + ": " + s);
        if (progress && ((i + 1) % 1024 == 0 || i + 1 == n)) progress(i + 1, n);
    }

    std::string dbf = find_sibling(shp_path, "dbf");
    if (!dbf.empty()) {
        layer.attributes = read_dbf(dbf);
        if (layer.attributes.row_count() != n) {
            layer.warnings.push_back("il .dbf ha " + std::to_string(layer.attributes.row_count()) +
                                     " righe ma il .shp ha " + std::to_string(n) + " record");
            DbfTable fixed;
            for (const auto& f : layer.attributes.fields()) fixed.add_field(f.name, f.type, f.length, f.decimals);
            fixed.language_driver = layer.attributes.language_driver;
            for (size_t i = 0; i < n; ++i) {
                if (i < layer.attributes.row_count()) fixed.add_raw_row(layer.attributes.raw_row(i));
                else fixed.add_row();
            }
            layer.attributes = std::move(fixed);
        }
    }
    else {
        layer.warnings.push_back("file .dbf non trovato: layer senza attributi");
        for (size_t i = 0; i < n; ++i) layer.attributes.add_row();
    }

    std::string prj = find_sibling(shp_path, "prj");
    if (!prj.empty()) read_text_file(prj, layer.prj);
    std::string cpg = find_sibling(shp_path, "cpg");
    if (!cpg.empty()) read_text_file(cpg, layer.cpg);
    return layer;
}

void save_shapefile(GEOSContextHandle_t ctx, const std::string& shp_path, const Layer& layer, const ProgressFn& progress) {
    if (layer.attributes.row_count() != layer.size())
        fail("numero di righe attributi diverso dal numero di geometrie");
    const ShapeFamily fam = shape_family(layer.shape_type);
    const ShapeType out_type = make_shape_type(fam, shape_has_z(layer.shape_type));
    if (out_type == ShapeType::Null)
        fail(std::string("tipo di layer non scrivibile: ") + shape_type_name(layer.shape_type));

    std::string path = shp_path;
    if (extension_lower(path) != "shp") path = change_extension(path, "shp");

    ShpWriter writer;
    writer.create(path, out_type);
    ShpRecord rec;
    for (size_t i = 0; i < layer.size(); ++i) {
        try {
            geos_to_record(ctx, layer.geometry(i), out_type, rec);
        }
        catch (const std::runtime_error& e) {
            fail("feature " + std::to_string(i + 1) + ": " + e.what());
        }
        writer.write(rec);
        if (progress && ((i + 1) % 1024 == 0 || i + 1 == layer.size())) progress(i + 1, layer.size());
    }
    writer.close();

    write_dbf(change_extension(path, "dbf"), layer.attributes);
    if (!layer.prj.empty()) write_text_file(change_extension(path, "prj"), layer.prj);
    if (!layer.cpg.empty()) write_text_file(change_extension(path, "cpg"), layer.cpg);
}

} // namespace geometron::io
