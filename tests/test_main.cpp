// Test automatici di geometron (nessuna dipendenza esterna oltre a GEOS).
//
//   geometron_tests                      esegue tutti i test
//   geometron_tests --write-samples DIR  genera i dati di esempio in DIR

#include "algo/line_snapper.h"
#include "algo/river_flow.h"
#include "commands/common.h"
#include "commands/flow_command.h"
#include "commands/info_command.h"
#include "commands/snap_command.h"
#include "core/geos_context.h"
#include "io/datasource.h"
#include "io/dbf_file.h"
#include "io/file_util.h"
#include "io/shapefile_layer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

using namespace geometron;
using algo::Coord;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::fprintf(stderr, "  FALLITO %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::string tmp_dir() {
    const char* t = std::getenv("TEMP");
    if (!t) t = std::getenv("TMPDIR");
#ifdef _WIN32
    return t ? std::string(t) + "\\" : std::string(".\\");
#else
    return t ? std::string(t) + "/" : std::string("/tmp/");
#endif
}

static io::FieldDef fdef(const char* name, io::FieldType t, int width = 0, int prec = 0) {
    io::FieldDef f;
    f.name = name; f.type = t; f.width = width; f.precision = prec;
    return f;
}

static GEOSGeometry* wkt(GeosContext& ctx, const char* text) {
    GEOSWKTReader* r = GEOSWKTReader_create_r(ctx);
    GEOSGeometry* g = GEOSWKTReader_read_r(ctx, r, text);
    GEOSWKTReader_destroy_r(ctx, r);
    if (!g) { std::fprintf(stderr, "WKT non valido: %s\n", text); std::exit(2); }
    return g;
}

static std::string to_wkt(GeosContext& ctx, const GEOSGeometry* g) {
    if (!g) return "NULL";
    GEOSWKTWriter* w = GEOSWKTWriter_create_r(ctx);
    GEOSWKTWriter_setTrim_r(ctx, w, 1);
    char* s = GEOSWKTWriter_write_r(ctx, w, g);
    std::string out = s ? s : "";
    GEOSFree_r(ctx, s);
    GEOSWKTWriter_destroy_r(ctx, w);
    return out;
}

static std::vector<Coord> ring_coords(GeosContext& ctx, const GEOSGeometry* poly, int ring = -1) {
    const GEOSGeometry* r = ring < 0 ? GEOSGetExteriorRing_r(ctx, poly) : GEOSGetInteriorRingN_r(ctx, poly, ring);
    const GEOSCoordSequence* s = GEOSGeom_getCoordSeq_r(ctx, r);
    unsigned n = 0;
    GEOSCoordSeq_getSize_r(ctx, s, &n);
    std::vector<Coord> out(n);
    for (unsigned i = 0; i < n; ++i) { GEOSCoordSeq_getX_r(ctx, s, i, &out[i].x); GEOSCoordSeq_getY_r(ctx, s, i, &out[i].y); }
    return out;
}

// Vero se tutti i vertici 'pts' compaiono, bit a bit e consecutivi (in un verso o nell'altro), nell'anello.
static bool ring_contains_sequence(const std::vector<Coord>& ring_closed, const std::vector<Coord>& pts) {
    std::vector<Coord> r(ring_closed.begin(), ring_closed.end() - 1);
    const size_t m = r.size();
    auto eq = [](const Coord& a, const Coord& b) { return a.x == b.x && a.y == b.y; };
    for (int dir = 0; dir < 2; ++dir) {
        for (size_t s = 0; s < m; ++s) {
            bool ok = true;
            for (size_t k = 0; k < pts.size() && ok; ++k) {
                size_t idx = dir == 0 ? (s + k) % m : (s + m - (k % m)) % m;
                ok = eq(r[idx], pts[k]);
            }
            if (ok) return true;
        }
    }
    return false;
}

static algo::SnapLine make_line(const std::vector<Coord>& pts) {
    algo::SnapLine l;
    l.pts = pts;
    l.minx = l.maxx = pts[0].x; l.miny = l.maxy = pts[0].y;
    for (auto& c : pts) {
        l.minx = std::min(l.minx, c.x); l.maxx = std::max(l.maxx, c.x);
        l.miny = std::min(l.miny, c.y); l.maxy = std::max(l.maxy, c.y);
    }
    return l;
}

// ------------------------------------------------------------------ test

static void test_args_and_paths() {
    CHECK(io::change_extension("a/b.c/file.shp", "dbf") == "a/b.c/file.dbf");
    CHECK(io::change_extension("a.dir/file", "shx") == "a.dir/file.shx");
    CHECK(io::extension_lower("X/Y.SHP") == "shp");
}

static void test_dbf_roundtrip() {
    io::AttributeTable t;
    t.add_field(fdef("Name", io::FieldType::String, 12));
    t.add_field(fdef("VALUE", io::FieldType::Real, 10, 3));
    t.add_field(fdef("COUNT", io::FieldType::Integer, 5));
    t.add_field(fdef("OK", io::FieldType::Boolean));
    t.add_field(fdef("DATA", io::FieldType::Date));
    t.add_field(fdef("Citta", io::FieldType::String, 20));
    size_t r0 = t.add_row();
    t.set(r0, 0, io::Value::text("Pippo"));
    t.set(r0, 1, io::Value::real(-12.3456));
    t.set(r0, 2, io::Value::integer(42));
    t.set(r0, 3, io::Value::boolean(true));
    t.set(r0, 4, io::Value::text("2024-02-29"));
    t.set(r0, 5, io::Value::text(u8"Forlì €"));
    size_t r1 = t.add_row();
    t.set(r1, 0, io::Value::text("nome troppo lungo per il campo"));
    t.set(r1, 2, io::Value::integer(1234567));      // non entra in 5 cifre: scritto come "*****"

    for (io::Codepage cp : { io::Codepage::Utf8, io::Codepage::Windows1252 }) {
        const std::string path = tmp_dir() + "geometron_test.dbf";
        io::write_dbf(path, t, cp);
        io::DbfReadResult rr = io::read_dbf(path, &cp);
        const io::AttributeTable& u = rr.table;
        CHECK(u.fields().size() == 6);
        CHECK(u.fields()[0].name == "Name");    // maiuscole/minuscole preservate
        CHECK(u.field_index("name") == 0);
        CHECK(u.row_count() == 2);
        CHECK(u.get(0, 0).as_text() == "Pippo");
        CHECK(std::fabs(u.get(0, 1).as_real() - (-12.346)) < 1e-9);
        CHECK(u.get(0, 2).is_integer() && u.get(0, 2).as_integer() == 42);
        CHECK(u.get(0, 3).is_boolean() && u.get(0, 3).as_boolean());
        CHECK(u.get(0, 4).as_text() == "2024-02-29");
        CHECK(u.get(0, 5).as_text() == u8"Forlì €");
        CHECK(u.get(1, 0).as_text() == "nome troppo");
        CHECK(u.get(1, 1).is_null());
        CHECK(u.get(1, 2).is_null());               // "*****" -> nullo
        CHECK(u.get(1, 3).is_null());
        CHECK(rr.codepage == cp);
    }
    // Senza .cpg la codifica viene dal byte LDID
    {
        const std::string path = tmp_dir() + "geometron_test.dbf";
        io::write_dbf(path, t, io::Codepage::Windows1252);
        io::DbfReadResult rr = io::read_dbf(path);
        CHECK(rr.codepage == io::Codepage::Windows1252);
        CHECK(rr.table.get(0, 5).as_text() == u8"Forlì €");
    }
}

static void test_shp_roundtrip() {
    GeosContext ctx;
    const std::string base = tmp_dir() + "geometron_rt_poly.shp";

    io::Layer layer(ctx);
    layer.shape_type = io::ShapeType::Polygon;
    layer.attributes.add_field(fdef("ID", io::FieldType::Integer, 6));
    // Poligono con buco scritto con orientamenti "sbagliati": il writer deve correggerli.
    const char* wkts[] = {
        "POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0), (2 2, 2 4, 4 4, 4 2, 2 2))",
        "MULTIPOLYGON (((20 0, 30 0, 30 10, 20 10, 20 0)), ((40 0, 50 0, 45 5, 40 0)))",
    };
    for (int i = 0; i < 2; ++i) {
        size_t r = layer.add_feature(wkt(ctx, wkts[i]));
        layer.attributes.set(r, 0, io::Value::integer(i + 1));
    }
    layer.add_feature(nullptr);                        // geometria nulla
    layer.crs_wkt = "PROJCS[\"test\"]";
    io::save_shapefile(ctx, base, layer);

    // Orientamento su disco: esterno orario, buco antiorario
    io::ShpReader rd;
    rd.open(base);
    CHECK(rd.record_count() == 3);
    io::ShpRecord rec;
    rd.read(0, rec);
    CHECK(rec.parts.size() == 2);
    auto area = [&](size_t part) {
        double a = 0;
        for (size_t i = rec.part_begin(part); i + 1 < rec.part_end(part); ++i)
            a += rec.points[i].x * rec.points[i + 1].y - rec.points[i + 1].x * rec.points[i].y;
        return a;
    };
    CHECK(area(0) < 0);
    CHECK(area(1) > 0);
    rd.read(2, rec);
    CHECK(rec.type == io::ShapeType::Null);
    rd.close();

    io::Layer back = io::load_shapefile(ctx, base);
    CHECK(back.size() == 3);
    CHECK(back.crs_wkt == layer.crs_wkt);
    for (int i = 0; i < 2; ++i) {
        GEOSGeometry* orig = wkt(ctx, wkts[i]);
        CHECK(GEOSEquals_r(ctx, orig, back.geometry(i)) == 1);
        GEOSGeom_destroy_r(ctx, orig);
        CHECK(back.attributes.get(i, 0).as_integer() == i + 1);
    }
    CHECK(GEOSGeomTypeId_r(ctx, back.geometry(1)) == GEOS_MULTIPOLYGON);
    CHECK(back.geometry(2) == nullptr);

    // Senza .shx: lettura sequenziale
    std::remove(io::change_extension(base, "shx").c_str());
    io::Layer noidx = io::load_shapefile(ctx, base);
    CHECK(noidx.size() == 3);
    CHECK(!noidx.warnings.empty());
}

static void test_shp_lines_and_z() {
    GeosContext ctx;
    const std::string path = tmp_dir() + "geometron_rt_linez.shp";
    io::Layer layer(ctx);
    layer.shape_type = io::ShapeType::PolyLineZ;
    layer.add_feature(wkt(ctx, "LINESTRING Z (0 0 1, 1 1 2, 2 0 3)"));
    layer.add_feature(wkt(ctx, "MULTILINESTRING Z ((0 0 0, 1 0 0), (5 5 5, 6 6 6))"));
    io::save_shapefile(ctx, path, layer);
    io::Layer back = io::load_shapefile(ctx, path);
    CHECK(back.shape_type == io::ShapeType::PolyLineZ);
    CHECK(to_wkt(ctx, back.geometry(0)) == "LINESTRING Z (0 0 1, 1 1 2, 2 0 3)");
    CHECK(to_wkt(ctx, back.geometry(1)) == "MULTILINESTRING Z ((0 0 0, 1 0 0), (5 5 5, 6 6 6))");

    const std::string ppath = tmp_dir() + "geometron_rt_pointz.shp";
    io::Layer pts(ctx);
    pts.shape_type = io::ShapeType::PointZ;
    pts.add_feature(wkt(ctx, "POINT Z (1 2 3)"));
    io::save_shapefile(ctx, ppath, pts);
    io::ShpReader rd;
    rd.open(ppath);
    io::ShpRecord rec;
    rd.read(0, rec);
    CHECK(rec.z.size() == 1 && rec.z[0] == 3.0);
    CHECK(rec.m.size() == 1);           // PointZ contiene anche M (bug dell'originale)
}

static void test_snap_square_edge() {
    GeosContext ctx;
    // Quadrato con il lato inferiore leggermente "sporco"
    GEOSGeometry* poly = wkt(ctx, "POLYGON ((0.02 -0.03, 4.9 0.05, 10.01 0.02, 10 10, 0 10, 0.02 -0.03))");
    const std::vector<Coord> line_pts = { {-0.05, 0.01, 0}, {2.5, 0.04, 0}, {5, -0.02, 0}, {7.5, 0.01, 0}, {10.04, -0.03, 0} };
    algo::LineIndex index({ make_line(line_pts) }, 0.2);
    algo::LineSnapper snapper(ctx, index);
    algo::SnapStats st;
    GEOSGeometry* out = snapper.snap(poly, st);
    CHECK(out != nullptr);
    if (out) {
        CHECK(GEOSisValid_r(ctx, out) == 1);
        auto ring = ring_coords(ctx, out);
        CHECK(ring_contains_sequence(ring, line_pts));
        CHECK(ring.size() == 5 + 2 + 1);   // 5 vertici della linea + (10,10),(0,10) + chiusura
        GEOSGeom_destroy_r(ctx, out);
    }
    CHECK(st.stretches_replaced == 1);
    GEOSGeom_destroy_r(ctx, poly);
}

static void test_snap_shared_boundary() {
    // Due poligoni adiacenti con il confine comune non coincidente: dopo lo snap
    // entrambi hanno esattamente i vertici della linea di confine.
    GeosContext ctx;
    GEOSGeometry* a = wkt(ctx, "POLYGON ((0 0, 5.03 0, 4.97 5, 5.02 10, 0 10, 0 0))");
    GEOSGeometry* b = wkt(ctx, "POLYGON ((4.98 0, 10 0, 10 10, 4.99 10, 5.04 6, 4.96 2, 4.98 0))");
    const std::vector<Coord> border = { {5, 0, 0}, {5.01, 2.5, 0}, {4.99, 5, 0}, {5, 7.5, 0}, {5, 10, 0} };
    algo::LineIndex index({ make_line(border) }, 0.1);
    algo::LineSnapper snapper(ctx, index);
    algo::SnapStats st;
    GEOSGeometry* oa = snapper.snap(a, st);
    GEOSGeometry* ob = snapper.snap(b, st);
    CHECK(oa && ob);
    if (oa && ob) {
        CHECK(ring_contains_sequence(ring_coords(ctx, oa), border));
        CHECK(ring_contains_sequence(ring_coords(ctx, ob), border));
        CHECK(GEOSisValid_r(ctx, oa) == 1);
        CHECK(GEOSisValid_r(ctx, ob) == 1);
        // Nessuna sovrapposizione e nessun buco tra i due poligoni
        GEOSGeometry* inter = GEOSIntersection_r(ctx, oa, ob);
        double ia = 0;
        GEOSArea_r(ctx, inter, &ia);
        CHECK(ia < 1e-12);
        GEOSGeometry* uni = GEOSUnion_r(ctx, oa, ob);
        double ua = 0;
        GEOSArea_r(ctx, uni, &ua);
        CHECK(std::fabs(ua - 100.0) < 1e-9);
        GEOSGeom_destroy_r(ctx, inter);
        GEOSGeom_destroy_r(ctx, uni);
    }
    if (oa) GEOSGeom_destroy_r(ctx, oa);
    if (ob) GEOSGeom_destroy_r(ctx, ob);
    GEOSGeom_destroy_r(ctx, a);
    GEOSGeom_destroy_r(ctx, b);
}

static void test_snap_partial_and_far() {
    GeosContext ctx;
    GEOSGeometry* poly = wkt(ctx, "POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))");
    // Linea che copre solo meta' del lato superiore e poi si allontana
    const std::vector<Coord> pts = { {2, 10.05, 0}, {4, 9.97, 0}, {6, 10.02, 0}, {7, 12, 0}, {8, 15, 0} };
    // Linea lontana
    const std::vector<Coord> far = { {20, 20, 0}, {30, 30, 0} };
    algo::LineIndex index({ make_line(pts), make_line(far) }, 0.1);
    algo::LineSnapper snapper(ctx, index);
    algo::SnapStats st;
    GEOSGeometry* out = snapper.snap(poly, st);
    CHECK(out != nullptr);
    if (out) {
        auto ring = ring_coords(ctx, out);
        std::vector<Coord> expected(pts.begin(), pts.begin() + 3);
        CHECK(ring_contains_sequence(ring, expected));
        CHECK(ring.size() == 4 + 3 + 1);
        CHECK(GEOSisValid_r(ctx, out) == 1);
        GEOSGeom_destroy_r(ctx, out);
    }
    GEOSGeom_destroy_r(ctx, poly);

    // Nessuna linea vicina -> nessuna modifica
    GEOSGeometry* p2 = wkt(ctx, "POLYGON ((100 100, 110 100, 110 110, 100 100))");
    CHECK(snapper.snap(p2, st) == nullptr);
    GEOSGeom_destroy_r(ctx, p2);
}

static void test_snap_two_lines_corner_and_hole() {
    GeosContext ctx;
    // Due linee che si incontrano nell'angolo (10,0) + un buco da agganciare a una linea chiusa
    GEOSGeometry* poly = wkt(ctx,
        "POLYGON ((0 0, 10.03 -0.02, 9.98 10, 0 10, 0 0), (3 3, 3.02 6, 6 6.01, 5.98 3, 3 3))");
    const std::vector<Coord> bottom = { {0, 0, 0}, {5, 0.01, 0}, {10, 0, 0} };
    const std::vector<Coord> right = { {10, 0, 0}, {10.01, 5, 0}, {10, 10, 0} };
    const std::vector<Coord> hole = { {3, 3, 0}, {6, 3, 0}, {6, 6, 0}, {4.5, 6.02, 0}, {3, 6, 0}, {3, 3, 0} };
    algo::LineIndex index({ make_line(bottom), make_line(right), make_line(hole) }, 0.1);
    algo::LineSnapper snapper(ctx, index);
    algo::SnapStats st;
    GEOSGeometry* out = snapper.snap(poly, st);
    CHECK(out != nullptr);
    if (out) {
        auto shell = ring_coords(ctx, out);
        CHECK(ring_contains_sequence(shell, { {0, 0, 0}, {5, 0.01, 0}, {10, 0, 0}, {10.01, 5, 0}, {10, 10, 0} }));
        CHECK(shell.size() == 7);   // 5 + (0,10) + chiusura
        auto h = ring_coords(ctx, out, 0);
        CHECK(h.size() == 6);
        CHECK(ring_contains_sequence(h, std::vector<Coord>(hole.begin(), hole.end() - 1)));
        CHECK(GEOSisValid_r(ctx, out) == 1);
        GEOSGeom_destroy_r(ctx, out);
    }
    GEOSGeom_destroy_r(ctx, poly);
}

// Griglia 3x3 di poligoni con lati fitti e "sporchi"; le linee di riferimento attraversano
// tutta la griglia e proseguono oltre gli angoli dei poligoni (caso tipico dei dati reali).
static void test_snap_grid_lines_through_corners() {
    GeosContext ctx;
    const int N = 3, K = 40;
    const double S = 10;
    auto jit = [&](double a, double b) { return 0.4 * S / K * std::sin(a * 12.9898 + b * 78.233); };
    auto vx = [&](int i, int k) { double y = k * S / K; return Coord{ i * S + ((i > 0 && i < N && k % K) ? 0.1 * S / K * std::sin(y) : 0), y, 0 }; };
    auto hy = [&](int j, int k) { double x = k * S / K; return Coord{ x, j * S + ((j > 0 && j < N && k % K) ? 0.1 * S / K * std::cos(x) : 0), 0 }; };

    std::vector<algo::SnapLine> lines;
    for (int i = 1; i < N; ++i) {
        std::vector<Coord> v, h;
        for (int k = 0; k <= K * N; ++k) { v.push_back(vx(i, k)); h.push_back(hy(i, k)); }
        lines.push_back(make_line(v));
        lines.push_back(make_line(h));
    }
    algo::LineIndex index(lines, 2.0 * S / K);     // tolleranza = 5 x rumore dei lati
    algo::LineSnapper snapper(ctx, index);
    algo::SnapStats st;

    std::vector<GEOSGeometry*> out;
    for (int r = 0; r < N; ++r) {
        for (int c = 0; c < N; ++c) {
            std::vector<Coord> ring;
            auto add = [&](Coord p, bool j) { if (j) { const double x = p.x; p.x += jit(p.x, p.y); p.y += jit(p.y, x); } ring.push_back(p); };
            for (int k = 0; k < K; ++k) add(hy(r, c * K + k), r > 0 && k > 0);
            for (int k = 0; k < K; ++k) add(vx(c + 1, r * K + k), c + 1 < N && k > 0);
            for (int k = K; k > 0; --k) add(hy(r + 1, c * K + k), r + 1 < N && k < K);
            for (int k = K; k > 0; --k) add(vx(c, r * K + k), c > 0 && k < K);
            ring.push_back(ring.front());
            std::vector<double> buf;
            for (auto& p : ring) { buf.push_back(p.x); buf.push_back(p.y); }
            GEOSGeometry* poly = GEOSGeom_createPolygon_r(ctx, GEOSGeom_createLinearRing_r(ctx,
                GEOSCoordSeq_copyFromBuffer_r(ctx, buf.data(), static_cast<unsigned>(ring.size()), 0, 0)), nullptr, 0);
            GEOSGeometry* g = snapper.snap(poly, st);
            out.push_back(g ? g : GEOSGeom_clone_r(ctx, poly));
            GEOSGeom_destroy_r(ctx, poly);
        }
    }
    CHECK(st.stretches_rejected == 0);
    CHECK(st.stretches_replaced == size_t(2 * N * (N - 1) * 2));    // ogni lato interno, da entrambe le parti
    double sum = 0;
    for (auto* g : out) { CHECK(GEOSisValid_r(ctx, g) == 1); double a = 0; GEOSArea_r(ctx, g, &a); sum += a; }
    GEOSGeometry* gc = GEOSGeom_createCollection_r(ctx, GEOS_GEOMETRYCOLLECTION, out.data(), static_cast<unsigned>(out.size()));
    GEOSGeometry* u = GEOSUnaryUnion_r(ctx, gc);
    double ua = 0;
    GEOSArea_r(ctx, u, &ua);
    CHECK(std::fabs(sum - ua) < 1e-9);                      // nessuna sovrapposizione
    CHECK(GEOSGeomTypeId_r(ctx, u) == GEOS_POLYGON);
    CHECK(GEOSGetNumInteriorRings_r(ctx, u) == 0);          // nessun buco tra i poligoni
    GEOSGeom_destroy_r(ctx, u);
    GEOSGeom_destroy_r(ctx, gc);
}

// Genera un set di dati di esempio: griglia 3x2 di particelle con confini interni
// "sporchi" e un layer di linee che rappresenta i confini corretti.
static void write_samples(const std::string& dir, GeosContext& ctx) {
    const std::string sep =
#ifdef _WIN32
        "\\";
#else
        "/";
#endif
    io::Layer parcels(ctx);
    parcels.shape_type = io::ShapeType::Polygon;
    parcels.attributes.add_field(fdef("ID", io::FieldType::Integer, 6));
    parcels.attributes.add_field(fdef("NOME", io::FieldType::String, 20));
    parcels.attributes.add_field(fdef("AREA_ORIG", io::FieldType::Real, 14, 3));
    parcels.codepage = io::Codepage::Utf8;

    // Confini "veri": x = 100, 200 (verticali); y = 100 (orizzontale). Griglia 0..300 x 0..200
    auto jitter = [](double v, int k) { return v + 0.35 * std::sin(1.7 * k + v * 0.013); };
    const double xs[] = { 0, 100, 200, 300 };
    const double ys[] = { 0, 100, 200 };
    int id = 1;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 3; ++c) {
            const double x0 = xs[c], x1 = xs[c + 1], y0 = ys[r], y1 = ys[r + 1];
            // Lati interni con vertici intermedi spostati (digitalizzazioni diverse)
            std::string w = "POLYGON ((";
            auto add = [&](double x, double y) { char b[64]; std::snprintf(b, sizeof b, "%.4f %.4f, ", x, y); w += b; };
            add(x0, y0);
            for (int k = 1; k < 4; ++k) add(x0 + (x1 - x0) * k / 4.0, y0 == 0 ? y0 : jitter(y0, k + id));
            add(x1, y0);
            for (int k = 1; k < 3; ++k) add(x1 == 300 ? x1 : jitter(x1, k + 2 * id), y0 + (y1 - y0) * k / 3.0);
            add(x1, y1);
            for (int k = 3; k >= 1; --k) add(x0 + (x1 - x0) * k / 4.0, y1 == 200 ? y1 : jitter(y1, k + 3 * id));
            add(x0, y1);
            for (int k = 2; k >= 1; --k) add(x0 == 0 ? x0 : jitter(x0, k + 4 * id), y0 + (y1 - y0) * k / 3.0);
            char b[64];
            std::snprintf(b, sizeof b, "%.4f %.4f))", x0, y0);
            w += b;
            GEOSGeometry* g = wkt(ctx, w.c_str());
            size_t row = parcels.add_feature(g);
            parcels.attributes.set(row, 0, io::Value::integer(id));
            parcels.attributes.set(row, 1, io::Value::text("particella " + std::to_string(id)));
            double a = 0;
            GEOSArea_r(ctx, g, &a);
            parcels.attributes.set(row, 2, io::Value::real(a));
            ++id;
        }
    }
    io::save_shapefile(ctx, dir + sep + "parcels.shp", parcels);

    io::Layer bounds(ctx);
    bounds.shape_type = io::ShapeType::PolyLine;
    bounds.attributes.add_field(fdef("TIPO", io::FieldType::String, 16));
    const char* lines_wkt[] = {
        "LINESTRING (100 0, 100.05 40, 99.95 80, 100 100, 100.02 150, 100 200)",
        "LINESTRING (200 0, 199.97 60, 200 100, 200.04 130, 199.98 170, 200 200)",
        "LINESTRING (0 100, 50 100.03, 100 100, 150 99.96, 200 100, 250 100.02, 300 100)",
    };
    for (const char* lw : lines_wkt) {
        size_t row = bounds.add_feature(wkt(ctx, lw));
        bounds.attributes.set(row, 0, io::Value::text("confine"));
    }
    io::save_shapefile(ctx, dir + sep + "boundaries.shp", bounds);
}

static void test_snap_command_end_to_end() {
    GeosContext ctx;
    const std::string dir = tmp_dir();
    write_samples(dir, ctx);
    const std::string out = dir + "geometron_snapped.shp";
    SnapCommand cmd;
    GlobalOptions g;
    g.quiet = true;
    g.overwrite = true;
    ConsoleRunContext rc(g);
    ParamValues pv = cmd.parse_args({ "--lines", dir + "boundaries.shp", "-p", dir + "parcels.shp",
                                      "--tolerance", "1,0", "--output", out });
    CHECK(pv.get("on-invalid") == "keep");              // default applicato
    CHECK(cmd.execute(pv, rc) == 0);

    // Senza sovrascrittura l'output esistente non viene toccato
    GlobalOptions g2 = g;
    g2.overwrite = false;
    ConsoleRunContext rc2(g2);
    bool threw = false;
    try { cmd.execute(pv, rc2); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);

    io::Layer res = io::load_shapefile(ctx, out);
    io::Layer orig = io::load_shapefile(ctx, dir + "parcels.shp");
    CHECK(res.size() == 6);
    CHECK(res.attributes.fields().size() == 3);
    CHECK(res.codepage == io::Codepage::Utf8);
    for (size_t i = 0; i < res.size(); ++i) {
        CHECK(res.attributes.row(i) == orig.attributes.row(i));
        CHECK(GEOSisValid_r(ctx, res.geometry(i)) == 1);
    }
    // Copertura senza buchi ne' sovrapposizioni: l'unione ha area 300*200
    GEOSGeometry* coll[6];
    for (size_t i = 0; i < 6; ++i) coll[i] = GEOSGeom_clone_r(ctx, res.geometry(i));
    GEOSGeometry* gc = GEOSGeom_createCollection_r(ctx, GEOS_GEOMETRYCOLLECTION, coll, 6);
    GEOSGeometry* u = GEOSUnaryUnion_r(ctx, gc);
    double ua = 0, sum = 0;
    GEOSArea_r(ctx, u, &ua);
    for (size_t i = 0; i < 6; ++i) { double a = 0; GEOSArea_r(ctx, res.geometry(i), &a); sum += a; }
    CHECK(std::fabs(ua - 60000.0) < 1e-6);
    CHECK(std::fabs(sum - 60000.0) < 1e-6);
    CHECK(GEOSGeomTypeId_r(ctx, u) == GEOS_POLYGON);
    GEOSGeom_destroy_r(ctx, u);
    GEOSGeom_destroy_r(ctx, gc);
}


static void test_layer_paths_and_params() {
    io::LayerPath a = io::parse_layer_path("C:\\dati\\catasto.gdb\\particelle");
    CHECK(a.format == io::LayerFormat::FileGDB);
    CHECK(a.container == "C:\\dati\\catasto.gdb");
    CHECK(a.table == "\\particelle");
    io::LayerPath b = io::parse_layer_path("/dati/Catasto.GDB/fd/particelle/");
    CHECK(b.format == io::LayerFormat::FileGDB && b.container == "/dati/Catasto.GDB" && b.table == "\\fd\\particelle");
    io::LayerPath c = io::parse_layer_path("/dati.gdb.old/x/particelle");
    CHECK(c.format == io::LayerFormat::Shapefile && c.container == "/dati.gdb.old/x/particelle.shp");
    bool threw = false;
    try { io::parse_layer_path("a.txt"); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { io::parse_layer_path("x/a.gdb"); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);

    // Parametri generati dalla descrizione del comando
    CommandRegistry reg;
    register_builtin_commands(reg);
    Command* snap = reg.find("snap");
    CHECK(snap != nullptr);
    threw = false;
    try { snap->parse_args({ "-l", "a.shp", "-p", "b.shp", "-o", "c.shp" }); }      // manca la tolleranza
    catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { snap->parse_args({ "-l", "a.shp", "-p", "b.shp", "-o", "c.shp", "-t", "x" }); }
    catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { snap->parse_args({ "-l", "a.shp", "-p", "b.shp", "-o", "c.shp", "-t", "1", "--on-invalid", "boh" }); }
    catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    ParamValues v = snap->parse_args({ "-l", "a.shp", "-p", "b.shp", "-o", "c.shp", "--tolerance=0.5", "--on-invalid", "fix" });
    CHECK(v.get_real("tolerance") == 0.5 && v.get("on-invalid") == "fix");
    CHECK(snap->help().find("--tolerance DIST") != std::string::npos);

    Command* info = reg.find("info");
    ParamValues iv = info->parse_args({ "dati.shp", "-c" });        // layer come argomento posizionale
    CHECK(iv.get("input") == "dati.shp" && iv.get_flag("check-valid"));
}


static algo::SnapLine mkline(std::initializer_list<std::pair<double, double>> pts, size_t feature) {
    algo::SnapLine l;
    for (auto& p : pts) l.pts.push_back(Coord{ p.first, p.second, 0 });
    l.feature = feature;
    return l;
}

static void test_flow_accumulation() {
    // D -> nodo (50,60) -> biforca in E e F; E e F confluiscono in G con H, poi I
    std::vector<algo::SnapLine> lines = {
        mkline({ { 50, 100 }, { 50, 60 } }, 0),                 // D
        mkline({ { 50, 60 }, { 20, 40 }, { 50, 20 } }, 1),      // E
        mkline({ { 50, 60 }, { 80, 40 }, { 50, 20 } }, 2),      // F
        mkline({ { 0, 20 }, { 50, 20 } }, 3),                   // H
        mkline({ { 50, 20 }, { 50, 0 } }, 4),                   // I
    };
    std::vector<double> local = { 10, 1, 2, 5, 3 };
    algo::FlowResult fr = algo::accumulate_flow(lines, local, 0);
    CHECK(fr.flow[0] == 10);
    CHECK(fr.flow[1] == 1 + 5);         // meta' del flusso di D
    CHECK(fr.flow[2] == 2 + 5);
    CHECK(fr.flow[3] == 5);
    CHECK(fr.flow[4] == 3 + 6 + 7 + 5);
    CHECK(fr.sources == 2 && fr.outlets == 1 && fr.bifurcations == 1 && fr.confluences == 1 && fr.cyclic_edges == 0);

    // Estremi quasi coincidenti: uniti solo con la tolleranza dei nodi
    std::vector<algo::SnapLine> gap = { mkline({ { 0, 0 }, { 10, 0 } }, 0), mkline({ { 10.001, 0 }, { 20, 0 } }, 1) };
    std::vector<double> one = { 1, 1 };
    CHECK(algo::accumulate_flow(gap, one, 0).flow[1] == 1);
    CHECK(algo::accumulate_flow(gap, one, 0.01).flow[1] == 2);

    // Ciclo: segnalato, nessun blocco
    std::vector<algo::SnapLine> cyc = { mkline({ { 0, 0 }, { 10, 0 } }, 0), mkline({ { 10, 0 }, { 0, 0 } }, 1) };
    algo::FlowResult fc = algo::accumulate_flow(cyc, one, 0);
    CHECK(fc.cyclic_edges > 0);
    CHECK(fc.flow[0] > 0 && fc.flow[1] > 0);
}

static void test_flow_command() {
    GeosContext ctx;
    const std::string dir = tmp_dir();
    io::Layer area(ctx);
    area.shape_type = io::ShapeType::Polygon;
    area.add_feature(wkt(ctx, "POLYGON ((0 0, 100 0, 100 100, 0 100, 0 0))"));
    io::save_shapefile(ctx, dir + "geometron_area.shp", area);

    // Due affluenti simmetrici confluiscono nel tratto C, che esce dall'area
    io::Layer rivers(ctx);
    rivers.shape_type = io::ShapeType::PolyLine;
    rivers.attributes.add_field(fdef("NOME", io::FieldType::String, 10));
    const char* names[] = { "A", "B", "C" };
    const char* lw[] = { "LINESTRING (20 90, 50 50)", "LINESTRING (80 90, 50 50)", "LINESTRING (50 50, 50 -10)" };
    for (int i = 0; i < 3; ++i) {
        size_t r = rivers.add_feature(wkt(ctx, lw[i]));
        rivers.attributes.set(r, 0, io::Value::text(names[i]));
    }
    io::save_shapefile(ctx, dir + "geometron_rivers.shp", rivers);

    FlowCommand cmd;
    GlobalOptions g;
    g.quiet = true;
    g.overwrite = true;
    ConsoleRunContext rc(g);
    ParamValues pv = cmd.parse_args({ "-a", dir + "geometron_area.shp", "-r", dir + "geometron_rivers.shp",
                                      "-s", "0.5", "-o", dir + "geometron_flow.shp", "-c", dir + "geometron_cells.shp" });
    CHECK(cmd.execute(pv, rc) == 0);

    io::Layer out = io::load_shapefile(ctx, dir + "geometron_flow.shp");
    CHECK(out.size() == 3);
    const int fi = out.attributes.field_index("FLUSSO"), ai = out.attributes.field_index("AREA_LOC");
    CHECK(fi >= 0 && ai >= 0);
    if (fi < 0 || ai < 0) return;
    double a[3], f[3];
    for (size_t i = 0; i < 3; ++i) {
        a[i] = out.attributes.get(i, static_cast<size_t>(ai)).as_real();
        f[i] = out.attributes.get(i, static_cast<size_t>(fi)).as_real();
        CHECK(out.attributes.get(i, 0).as_text() == names[i]);      // attributi originali preservati
    }
    CHECK(std::fabs(a[0] + a[1] + a[2] - 10000.0) < 1e-3);        // tutta l'area e' assegnata
    CHECK(std::fabs(a[0] - a[1]) < 0.01 * a[0]);                    // simmetria
    CHECK(f[0] == a[0] && f[1] == a[1]);                           // sorgenti
    CHECK(std::fabs(f[2] - 10000.0) < 1e-3);                       // il tratto finale raccoglie tutto

    io::Layer cells = io::load_shapefile(ctx, dir + "geometron_cells.shp");
    CHECK(cells.size() == 3);
    double sum = 0;
    for (size_t i = 0; i < cells.size(); ++i) {
        double x = 0;
        GEOSArea_r(ctx, cells.geometry(i), &x);
        sum += x;
        CHECK(GEOSisValid_r(ctx, cells.geometry(i)) == 1);
    }
    CHECK(std::fabs(sum - 10000.0) < 1e-3);
}

#ifdef GEOMETRON_WITH_FILEGDB
static void remove_tree(const std::string& dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

static void test_filegdb_roundtrip() {
    GeosContext ctx;
    const std::string gdb = tmp_dir() + "geometron_test.gdb";
    remove_tree(gdb);

    io::Layer layer(ctx);
    layer.shape_type = io::ShapeType::Polygon;
    layer.crs_wkt = "PROJCS[\"WGS_1984_UTM_Zone_32N\",GEOGCS[\"GCS_WGS_1984\",DATUM[\"D_WGS_1984\",SPHEROID[\"WGS_1984\",6378137.0,298.257223563]],"
                    "PRIMEM[\"Greenwich\",0.0],UNIT[\"Degree\",0.0174532925199433]],PROJECTION[\"Transverse_Mercator\"],"
                    "PARAMETER[\"False_Easting\",500000.0],PARAMETER[\"False_Northing\",0.0],PARAMETER[\"Central_Meridian\",9.0],"
                    "PARAMETER[\"Scale_Factor\",0.9996],PARAMETER[\"Latitude_Of_Origin\",0.0],UNIT[\"Meter\",1.0]]";
    layer.attributes.add_field(fdef("ID", io::FieldType::Integer));
    layer.attributes.add_field(fdef("BIG", io::FieldType::Integer));
    layer.attributes.add_field(fdef("Nome campo", io::FieldType::String, 10));
    layer.attributes.add_field(fdef("VAL", io::FieldType::Real));
    layer.attributes.add_field(fdef("DATA", io::FieldType::Date));
    layer.attributes.add_field(fdef("OK", io::FieldType::Boolean));
    const char* wkts[] = {
        "POLYGON ((500000 0, 500010 0, 500010 10, 500000 10, 500000 0), (500002 2, 500004 2, 500004 4, 500002 4, 500002 2))",
        "MULTIPOLYGON (((500020 0, 500030 0, 500030 10, 500020 10, 500020 0)), ((500040 0, 500050 0, 500045 5, 500040 0)))",
    };
    for (int i = 0; i < 2; ++i) {
        size_t r = layer.add_feature(wkt(ctx, wkts[i]));
        layer.attributes.set(r, 0, io::Value::integer(i + 1));
        layer.attributes.set(r, 1, io::Value::integer(10000000000LL + i));
        layer.attributes.set(r, 2, io::Value::text(i ? u8"citt\u00e0 \u20ac lunga oltre dieci" : "uno"));
        layer.attributes.set(r, 3, io::Value::real(1.25 * i));
        layer.attributes.set(r, 4, io::Value::text("2024-02-29"));
        layer.attributes.set(r, 5, io::Value::boolean(i == 0));
    }
    layer.add_feature(nullptr);

    const std::string path = gdb + "/particelle";
    CHECK(!io::layer_exists(path));
    io::save_layer(ctx, path, layer, false);
    CHECK(io::layer_exists(path));
    bool threw = false;
    try { io::save_layer(ctx, path, layer, false); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);
    io::save_layer(ctx, path, layer, true);            // sovrascrittura

    const auto names = io::list_filegdb_layers(gdb);
    CHECK(names.size() == 1 && names[0] == "\\particelle");

    io::Layer back = io::load_layer(ctx, path);
    CHECK(back.size() == 3);
    CHECK(io::shape_family(back.shape_type) == io::ShapeFamily::Polygon);
    CHECK(back.grid.valid && back.grid.xy_resolution > 0);
    CHECK(back.crs_wkt.find("UTM_Zone_32N") != std::string::npos);
    const auto& f = back.attributes.fields();
    CHECK(f.size() == 6);
    CHECK(back.attributes.field_index("Nome_campo") == 2);
    for (int i = 0; i < 2; ++i) {
        GEOSGeometry* orig = wkt(ctx, wkts[i]);
        CHECK(GEOSEquals_r(ctx, orig, back.geometry(i)) == 1);
        GEOSGeom_destroy_r(ctx, orig);
        CHECK(back.attributes.get(i, 0).as_integer() == i + 1);
        CHECK(back.attributes.get(i, 1).as_integer() == 10000000000LL + i);
        CHECK(back.attributes.get(i, 2).as_text() == (i ? u8"citt\u00e0 \u20ac lunga oltre dieci" : "uno"));
        CHECK(back.attributes.get(i, 3).as_real() == 1.25 * i);
        CHECK(back.attributes.get(i, 4).as_text() == "2024-02-29");
        CHECK(back.attributes.get(i, 5).as_boolean() == (i == 0));
    }
    CHECK(back.geometry(2) == nullptr);

    // Riscrittura in un'altra tabella: la griglia letta viene conservata
    io::save_layer(ctx, gdb + "/copia", back, false);
    io::Layer back2 = io::load_layer(ctx, gdb + "/copia");
    CHECK(back2.grid.xy_resolution == back.grid.xy_resolution && back2.grid.false_x == back.grid.false_x);

    // Snap da/verso FileGDB e shapefile mescolati
    write_samples(tmp_dir(), ctx);
    io::Layer lines = io::load_layer(ctx, tmp_dir() + "boundaries.shp");
    io::save_layer(ctx, gdb + "/confini", lines, true);
    SnapCommand cmd;
    GlobalOptions g;
    g.quiet = true;
    ConsoleRunContext rc(g);
    ParamValues pv = cmd.parse_args({ "-l", gdb + "/confini", "-p", tmp_dir() + "parcels.shp", "-t", "1", "-o", gdb + "/snapped" });
    CHECK(cmd.execute(pv, rc) == 0);
    io::Layer snapped = io::load_layer(ctx, gdb + "/snapped");
    CHECK(snapped.size() == 6);
    for (size_t i = 0; i < snapped.size(); ++i) CHECK(GEOSisValid_r(ctx, snapped.geometry(i)) == 1);
    remove_tree(gdb);
}
#endif

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--write-samples") {
        GeosContext ctx;
        write_samples(argv[2], ctx);
        std::printf("dati di esempio scritti in %s\n", argv[2]);
        return 0;
    }

    struct T { const char* name; std::function<void()> fn; };
    const T tests[] = {
        { "percorsi", test_args_and_paths },
        { "dbf roundtrip", test_dbf_roundtrip },
        { "shp roundtrip poligoni", test_shp_roundtrip },
        { "shp linee e Z", test_shp_lines_and_z },
        { "snap lato del quadrato", test_snap_square_edge },
        { "snap confine condiviso", test_snap_shared_boundary },
        { "snap parziale e linee lontane", test_snap_partial_and_far },
        { "snap angolo tra due linee e buco", test_snap_two_lines_corner_and_hole },
        { "snap griglia con linee passanti", test_snap_grid_lines_through_corners },
        { "comando snap end-to-end", test_snap_command_end_to_end },
        { "percorsi layer e parametri comandi", test_layer_paths_and_params },
        { "flusso: accumulo sul grafo", test_flow_accumulation },
        { "flusso: comando con bacini di Voronoi", test_flow_command },
#ifdef GEOMETRON_WITH_FILEGDB
        { "file geodatabase", test_filegdb_roundtrip },
#endif
    };
    for (const auto& t : tests) {
        const int before = g_failures;
        try { t.fn(); }
        catch (const std::exception& e) { ++g_failures; std::fprintf(stderr, "  ECCEZIONE: %s\n", e.what()); }
        std::printf("[%s] %s\n", g_failures == before ? " ok " : "FAIL", t.name);
    }
    std::printf("\n%d controlli, %d falliti\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
