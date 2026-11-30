// Lettura/scrittura di feature class in file geodatabase (.gdb) con la
// Esri File Geodatabase API (https://github.com/Esri/file-geodatabase-api, Apache 2.0).
//
// La geometria viaggia come ShapeBuffer, che ha lo stesso formato binario dei record
// shapefile: si riusano decode_shape/encode_shape e la conversione record <-> GEOS.
// La FileGDB API (fino alla 1.5.5) non e' thread-safe: viene usata solo dal thread principale.

#include "datasource.h"
#include "byte_order.h"
#include "file_util.h"

#include <stdexcept>

#ifdef GEOMETRON_WITH_FILEGDB

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#endif
#include <FileGDBAPI.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>
#include <map>

namespace geometron::io {

using namespace FileGDBAPI;

namespace {

std::string error_text(fgdbError hr) {
    std::wstring desc;
    ErrorInfo::GetErrorDescription(hr, desc);
    std::string s = wide_to_utf8(desc);
    int n = 0;
    ErrorInfo::GetErrorRecordCount(n);
    for (int i = 0; i < n; ++i) {
        fgdbError code;
        std::wstring rec;
        ErrorInfo::GetErrorRecord(i, code, rec);
        if (!rec.empty()) s += " - " + wide_to_utf8(rec);
    }
    ErrorInfo::ClearErrors();
    char b[32];
    std::snprintf(b, sizeof b, " (codice %d)", static_cast<int>(hr));
    return s + b;
}

void check(fgdbError hr, const std::string& what) {
    if (hr != S_OK) throw std::runtime_error("FileGDB: " + what + ": " + error_text(hr));
}

std::wstring W(const std::string& s) { return utf8_to_wide(s); }

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// Geodatabase aperta con chiusura automatica.
struct GdbHandle {
    Geodatabase gdb;
    bool open = false;
    ~GdbHandle() { if (open) CloseGeodatabase(gdb); }
};

void open_gdb(GdbHandle& h, const std::string& path, bool create_if_missing) {
    if (create_if_missing && !directory_exists(path)) {
        check(CreateGeodatabase(W(path), h.gdb), "impossibile creare la geodatabase " + path);
    }
    else {
        if (!directory_exists(path)) throw std::runtime_error("geodatabase inesistente: " + path);
        check(OpenGeodatabase(W(path), h.gdb), "impossibile aprire la geodatabase " + path);
    }
    h.open = true;
}

std::string iso_date(const struct tm& t) {
    char b[64];
    if (t.tm_hour || t.tm_min || t.tm_sec)
        std::snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    else
        std::snprintf(b, sizeof b, "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    return b;
}

bool parse_date(const std::string& s, struct tm& t) {
    std::memset(&t, 0, sizeof t);
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    std::string digits;
    for (char c : s) if (c >= '0' && c <= '9') digits += c;
    if (digits.size() < 8) return false;
    y = std::atoi(digits.substr(0, 4).c_str());
    mo = std::atoi(digits.substr(4, 2).c_str());
    d = std::atoi(digits.substr(6, 2).c_str());
    if (digits.size() >= 14) {
        h = std::atoi(digits.substr(8, 2).c_str());
        mi = std::atoi(digits.substr(10, 2).c_str());
        se = std::atoi(digits.substr(12, 2).c_str());
    }
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d;
    t.tm_hour = h; t.tm_min = mi; t.tm_sec = se;
    return true;
}

ShapeFamily family_of(GeometryType gt) {
    switch (gt) {
    case geometryPoint: return ShapeFamily::Point;
    case geometryMultipoint: return ShapeFamily::MultiPoint;
    case geometryPolyline: return ShapeFamily::PolyLine;
    case geometryPolygon: return ShapeFamily::Polygon;
    default: return ShapeFamily::Unknown;
    }
}

GeometryType geometry_type_of(ShapeFamily f) {
    switch (f) {
    case ShapeFamily::Point: return geometryPoint;
    case ShapeFamily::MultiPoint: return geometryMultipoint;
    case ShapeFamily::PolyLine: return geometryPolyline;
    case ShapeFamily::Polygon: return geometryPolygon;
    default: return geometryNull;
    }
}

// Nome di campo valido per FileGDB: lettere/cifre/underscore, inizia con una lettera, max 64.
std::string sanitize_field_name(const std::string& n) {
    std::string r;
    for (unsigned char c : n) r += (std::isalnum(c) || c == '_' || c >= 0x80) ? static_cast<char>(c) : '_';
    if (r.empty() || !(std::isalpha(static_cast<unsigned char>(r[0])) || static_cast<unsigned char>(r[0]) >= 0x80)) r = "F" + r;
    return utf8_truncate(r, 64);
}

} // namespace

// --------------------------------------------------------------------- lettura

Layer load_filegdb(GEOSContextHandle_t ctx, const LayerPath& p, const ProgressFn& progress) {
    GdbHandle h;
    open_gdb(h, p.container, false);
    Table table;
    check(h.gdb.OpenTable(W(p.table), table), "impossibile aprire la tabella " + p.table + " in " + p.container);

    std::vector<FileGDBAPI::FieldDef> defs;
    check(table.GetFields(defs), "lettura dei campi");

    Layer layer(ctx);
    layer.codepage = Codepage::Utf8;

    struct Src { std::wstring name; FileGDBAPI::FieldType gdb_type; int attr; };
    std::vector<Src> srcs;
    std::wstring shape_field;
    ShapeFamily family = ShapeFamily::Unknown;
    bool has_z = false;

    for (auto& d : defs) {
        std::wstring wname;
        FileGDBAPI::FieldType t;
        int len = 0;
        d.GetName(wname);
        d.GetType(t);
        d.GetLength(len);
        const std::string name = wide_to_utf8(wname);
        switch (t) {
        case fieldTypeGeometry: {
            GeometryDef gd;
            d.GetGeometryDef(gd);
            GeometryType gt;
            gd.GetGeometryType(gt);
            gd.GetHasZ(has_z);
            family = family_of(gt);
            shape_field = wname;
            SpatialReference sr;
            if (gd.GetSpatialReference(sr) == S_OK) {
                std::wstring wkt;
                // Un riferimento sconosciuto viene restituito come GUID "{...}": non e' un WKT.
                if (sr.GetSpatialReferenceText(wkt) == S_OK && !wkt.empty() && wkt[0] != L'{') layer.crs_wkt = wide_to_utf8(wkt);
                CoordGrid& g = layer.grid;
                g.valid = sr.GetXYFalseOrigin(g.false_x, g.false_y) == S_OK && sr.GetXYResolution(g.xy_resolution) == S_OK &&
                          sr.GetXYTolerance(g.xy_tolerance) == S_OK;
                sr.GetSpatialReferenceID(g.srid);
                if (has_z) { sr.GetZFalseOrigin(g.false_z); sr.GetZResolution(g.z_resolution); sr.GetZTolerance(g.z_tolerance); }
            }
            break;
        }
        case fieldTypeOID:
            break;                                              // l'OBJECTID viene rigenerato
        case fieldTypeBlob: case fieldTypeRaster: case fieldTypeXML:
            layer.warnings.push_back("campo " + name + " ignorato (tipo non supportato)");
            break;
        default: {
            // Shape_Length / Shape_Area sono calcolati dalla geodatabase: non si copiano.
            const std::string u = upper(name);
            if (u == "SHAPE_LENGTH" || u == "SHAPE_AREA" || u == upper(wide_to_utf8(shape_field)) + "_LENGTH" ||
                u == upper(wide_to_utf8(shape_field)) + "_AREA")
                break;
            io::FieldDef fd;
            fd.name = name;
            switch (t) {
            case fieldTypeSmallInteger: fd.type = io::FieldType::Integer; fd.width = 6; break;
            case fieldTypeInteger: fd.type = io::FieldType::Integer; fd.width = 11; break;
            case fieldTypeSingle: fd.type = io::FieldType::Real; fd.width = 0; break;
            case fieldTypeDouble: fd.type = io::FieldType::Real; fd.width = 0; break;
            case fieldTypeString: fd.type = io::FieldType::String; fd.width = len; break;
            case fieldTypeDate: fd.type = io::FieldType::Date; break;
            case fieldTypeGUID: case fieldTypeGlobalID: fd.type = io::FieldType::String; fd.width = 38; break;
            default: fd.type = io::FieldType::String; break;
            }
            const int idx = static_cast<int>(layer.attributes.add_field(fd));
            srcs.push_back(Src{ wname, t, idx });
        }
        }
    }
    if (shape_field.empty()) throw std::runtime_error("la tabella " + p.table + " non ha un campo geometria");
    if (family == ShapeFamily::Unknown) throw std::runtime_error("tipo geometrico non supportato in " + p.table);
    layer.shape_type = make_shape_type(family, has_z);

    int total = 0;
    table.GetRowCount(total);

    EnumRows rows;
    check(table.Search(L"*", L"", true, rows), "lettura delle righe");
    Row row;
    ShapeBuffer sb;
    ShpRecord rec;
    size_t n = 0;
    bool warned_curves = false;
    while (rows.Next(row) == S_OK) {
        // Geometria
        GEOSGeometry* g = nullptr;
        bool is_null = true;
        row.IsNull(shape_field, is_null);
        if (!is_null && row.GetGeometry(sb) == S_OK && !sb.IsEmpty()) {
            bool curves = false;
            try {
                decode_shape(sb.shapeBuffer, sb.inUseLength, rec, &curves);
            }
            catch (const std::runtime_error& e) {
                throw std::runtime_error("riga " + std::to_string(n + 1) + " di " + p.table + ": " + e.what());
            }
            if (curves && !warned_curves) {
                layer.warnings.push_back("alcune geometrie contengono archi di curva: vengono usati solo i vertici");
                warned_curves = true;
            }
            std::vector<std::string> w;
            g = record_to_geos(ctx, rec, &w);
            for (auto& s : w) layer.warnings.push_back("riga " + std::to_string(n + 1) + ": " + s);
        }
        layer.push_geometry(g);

        // Attributi
        const size_t r = layer.attributes.add_row();
        for (const auto& s : srcs) {
            bool null = true;
            row.IsNull(s.name, null);
            if (null) continue;
            Value v;
            switch (s.gdb_type) {
            case fieldTypeSmallInteger: { short x = 0; row.GetShort(s.name, x); v = Value::integer(x); break; }
            case fieldTypeInteger: { int32 x = 0; row.GetInteger(s.name, x); v = Value::integer(x); break; }
            case fieldTypeSingle: { float x = 0; row.GetFloat(s.name, x); v = Value::real(x); break; }
            case fieldTypeDouble: { double x = 0; row.GetDouble(s.name, x); v = Value::real(x); break; }
            case fieldTypeString: { std::wstring x; row.GetString(s.name, x); v = Value::text(wide_to_utf8(x)); break; }
            case fieldTypeDate: { struct tm t {}; row.GetDate(s.name, t); v = Value::text(iso_date(t)); break; }
            case fieldTypeGUID: case fieldTypeGlobalID: {
                Guid x;
                if (s.gdb_type == fieldTypeGlobalID) row.GetGlobalID(x); else row.GetGUID(s.name, x);
                std::wstring gs;
                x.ToString(gs);
                v = Value::text(wide_to_utf8(gs));
                break;
            }
            default: break;
            }
            layer.attributes.set(r, static_cast<size_t>(s.attr), std::move(v));
        }
        ++n;
        if (progress && (n % 1024 == 0)) progress(n, static_cast<size_t>(std::max(total, 0)));
    }
    rows.Close();
    if (progress) progress(n, n);
    h.gdb.CloseTable(table);
    return layer;
}

// ------------------------------------------------------------------- esistenza

bool filegdb_layer_exists(const LayerPath& p) {
    if (!directory_exists(p.container)) return false;
    GdbHandle h;
    open_gdb(h, p.container, false);
    Table t;
    if (h.gdb.OpenTable(W(p.table), t) != S_OK) { ErrorInfo::ClearErrors(); return false; }
    h.gdb.CloseTable(t);
    return true;
}

std::vector<std::string> list_filegdb_layers(const std::string& gdb_path) {
    GdbHandle h;
    open_gdb(h, gdb_path, false);
    std::vector<std::string> out;
    std::vector<std::wstring> v;
    if (h.gdb.GetChildDatasets(L"\\", L"Feature Class", v) == S_OK)
        for (auto& w : v) out.push_back(wide_to_utf8(w));
    std::vector<std::wstring> fds;
    if (h.gdb.GetChildDatasets(L"\\", L"Feature Dataset", fds) == S_OK) {
        for (auto& fd : fds) {
            std::vector<std::wstring> c;
            if (h.gdb.GetChildDatasets(fd, L"Feature Class", c) == S_OK)
                for (auto& w : c) out.push_back(wide_to_utf8(w));
        }
    }
    ErrorInfo::ClearErrors();
    return out;
}

// -------------------------------------------------------------------- scrittura

void save_filegdb(GEOSContextHandle_t ctx, const LayerPath& p, const Layer& layer, bool overwrite, const ProgressFn& progress) {
    const ShapeFamily fam = shape_family(layer.shape_type);
    const bool has_z = shape_has_z(layer.shape_type);
    const ShapeType out_type = make_shape_type(fam, has_z);
    if (out_type == ShapeType::Null)
        throw std::runtime_error(std::string("tipo di layer non scrivibile: ") + shape_type_name(layer.shape_type));
    if (layer.attributes.row_count() != layer.size())
        throw std::runtime_error("numero di righe attributi diverso dal numero di geometrie");

    GdbHandle h;
    open_gdb(h, p.container, true);

    {   // Tabella gia' esistente?
        Table t;
        if (h.gdb.OpenTable(W(p.table), t) == S_OK) {
            h.gdb.CloseTable(t);
            if (!overwrite)
                throw std::runtime_error("la tabella " + p.table + " esiste gia' in " + p.container + " (usare --overwrite / -y per sovrascriverla)");
            check(h.gdb.Delete(W(p.table), L"Feature Class"), "impossibile eliminare la tabella esistente " + p.table);
        }
        ErrorInfo::ClearErrors();
    }

    // Estensione dei dati (per l'origine della griglia di coordinate)
    double minx = 0, miny = 0, maxx = 0, maxy = 0, minz = 0;
    bool has_ext = false;
    for (size_t i = 0; i < layer.size(); ++i) {
        const GEOSGeometry* g = layer.geometry(i);
        if (!g || GEOSisEmpty_r(ctx, g) == 1) continue;
        double a, b, c, d;
        GEOSGeom_getXMin_r(ctx, g, &a); GEOSGeom_getYMin_r(ctx, g, &b);
        GEOSGeom_getXMax_r(ctx, g, &c); GEOSGeom_getYMax_r(ctx, g, &d);
        if (!has_ext) { minx = a; miny = b; maxx = c; maxy = d; has_ext = true; }
        else { minx = std::min(minx, a); miny = std::min(miny, b); maxx = std::max(maxx, c); maxy = std::max(maxy, d); }
    }
    (void)minz;

    // Sistema di riferimento e griglia: si conservano quelli d'origine se noti,
    // altrimenti griglia fine (1e-9 per coordinate geografiche, 1e-4 per proiettate).
    SpatialReference sr;
    if (!layer.crs_wkt.empty()) sr.SetSpatialReferenceText(W(layer.crs_wkt));
    if (layer.grid.valid) {
        if (layer.grid.srid > 0) sr.SetSpatialReferenceID(layer.grid.srid);
        sr.SetXYFalseOrigin(layer.grid.false_x, layer.grid.false_y);
        sr.SetXYResolution(layer.grid.xy_resolution);
        sr.SetXYTolerance(layer.grid.xy_tolerance);
        if (has_z && layer.grid.z_resolution > 0) {
            sr.SetZFalseOrigin(layer.grid.false_z);
            sr.SetZResolution(layer.grid.z_resolution);
            sr.SetZTolerance(layer.grid.z_tolerance);
        }
    }
    else {
        const bool geographic = layer.crs_wkt.rfind("GEOGCS", 0) == 0;
        const double res = geographic ? 1e-9 : 1e-4;
        const double span = has_ext ? std::max(maxx - minx, maxy - miny) : 0.0;
        sr.SetXYFalseOrigin(std::floor(minx - span - 1000.0), std::floor(miny - span - 1000.0));
        sr.SetXYResolution(res);
        sr.SetXYTolerance(res * 10.0);
        if (has_z) { sr.SetZFalseOrigin(-100000.0); sr.SetZResolution(1e-4); sr.SetZTolerance(1e-3); }
    }

    GeometryDef gd;
    gd.SetGeometryType(geometry_type_of(fam));
    gd.SetHasZ(has_z);
    gd.SetHasM(false);
    gd.SetSpatialReference(sr);

    std::vector<FileGDBAPI::FieldDef> defs;
    {
        FileGDBAPI::FieldDef oid;
        oid.SetName(L"OBJECTID");
        oid.SetType(fieldTypeOID);
        oid.SetIsNullable(false);
        defs.push_back(oid);
        FileGDBAPI::FieldDef shp;
        shp.SetName(L"SHAPE");
        shp.SetType(fieldTypeGeometry);
        shp.SetIsNullable(true);
        shp.SetGeometryDef(gd);
        defs.push_back(shp);
    }

    // Campi attributo: nomi validi e univoci; tipi FileGDB
    const auto& fields = layer.attributes.fields();
    std::vector<std::wstring> names(fields.size());
    std::vector<FileGDBAPI::FieldType> types(fields.size());
    std::vector<std::string> used = { "OBJECTID", "SHAPE" };
    for (size_t k = 0; k < fields.size(); ++k) {
        const io::FieldDef& f = fields[k];
        std::string n = sanitize_field_name(f.name);
        std::string cand = n;
        for (int i = 1; std::find(used.begin(), used.end(), upper(cand)) != used.end(); ++i)
            cand = utf8_truncate(n, 60) + "_" + std::to_string(i);
        used.push_back(upper(cand));
        names[k] = W(cand);

        FileGDBAPI::FieldDef d;
        d.SetName(names[k]);
        d.SetIsNullable(true);
        switch (f.type) {
        case io::FieldType::Integer: {
            bool fits = true;           // int32? altrimenti double
            for (size_t r = 0; r < layer.attributes.row_count() && fits; ++r) {
                const Value& v = layer.attributes.get(r, k);
                if (v.is_null()) continue;
                const int64_t x = v.as_integer();
                fits = x >= std::numeric_limits<int32_t>::min() && x <= std::numeric_limits<int32_t>::max();
            }
            types[k] = fits ? fieldTypeInteger : fieldTypeDouble;
            break;
        }
        case io::FieldType::Real: types[k] = fieldTypeDouble; break;
        case io::FieldType::Date: types[k] = fieldTypeDate; break;
        case io::FieldType::Boolean: types[k] = fieldTypeSmallInteger; break;
        case io::FieldType::String: {
            types[k] = fieldTypeString;
            int len = std::max(f.width, 1);
            for (size_t r = 0; r < layer.attributes.row_count(); ++r) {
                const Value& v = layer.attributes.get(r, k);
                if (!v.is_null()) len = std::max(len, static_cast<int>(utf8_to_wide(v.as_text()).size()));
            }
            d.SetLength(len);
            break;
        }
        }
        d.SetType(types[k]);
        defs.push_back(d);
    }

    Table table;
    check(h.gdb.CreateTable(W(p.table), defs, L"DEFAULTS", table), "impossibile creare la tabella " + p.table);
    table.SetWriteLock();
    table.LoadOnlyMode(true);

    ShpRecord rec;
    ByteWriter bw;
    for (size_t i = 0; i < layer.size(); ++i) {
        Row row;
        check(table.CreateRowObject(row), "creazione riga");
        try {
            geos_to_record(ctx, layer.geometry(i), out_type, rec);
        }
        catch (const std::runtime_error& e) {
            throw std::runtime_error("feature " + std::to_string(i + 1) + ": " + e.what());
        }
        if (rec.type != ShapeType::Null) {
            bw.data().clear();
            encode_shape(rec, bw, true);
            ShapeBuffer sb(bw.size());
            std::memcpy(sb.shapeBuffer, bw.data().data(), bw.size());
            sb.inUseLength = bw.size();
            check(row.SetGeometry(sb), "scrittura geometria della feature " + std::to_string(i + 1));
        }
        for (size_t k = 0; k < fields.size(); ++k) {
            const Value& v = layer.attributes.get(i, k);
            if (v.is_null()) { row.SetNull(names[k]); continue; }
            fgdbError hr = S_OK;
            switch (types[k]) {
            case fieldTypeInteger: hr = row.SetInteger(names[k], static_cast<int32>(v.as_integer())); break;
            case fieldTypeSmallInteger: hr = row.SetShort(names[k], static_cast<short>(v.as_boolean() ? 1 : 0)); break;
            case fieldTypeDouble: hr = row.SetDouble(names[k], v.as_real()); break;
            case fieldTypeString: hr = row.SetString(names[k], W(v.as_text())); break;
            case fieldTypeDate: {
                struct tm t {};
                if (parse_date(v.as_text(), t)) hr = row.SetDate(names[k], t);
                else row.SetNull(names[k]);
                break;
            }
            default: break;
            }
            check(hr, "scrittura del campo " + fields[k].name + " della feature " + std::to_string(i + 1));
        }
        check(table.Insert(row), "inserimento della feature " + std::to_string(i + 1));
        if (progress && ((i + 1) % 1024 == 0 || i + 1 == layer.size())) progress(i + 1, layer.size());
    }
    table.LoadOnlyMode(false);
    table.FreeWriteLock();
    h.gdb.CloseTable(table);
}

} // namespace geometron::io

#else // !GEOMETRON_WITH_FILEGDB

namespace geometron::io {

[[noreturn]] static void no_filegdb() {
    throw std::runtime_error("supporto FileGDB non disponibile: ricompilare con la Esri File Geodatabase API "
                             "(GEOMETRON_WITH_FILEGDB, vedi README)");
}

Layer load_filegdb(GEOSContextHandle_t, const LayerPath&, const ProgressFn&) { no_filegdb(); }
void save_filegdb(GEOSContextHandle_t, const LayerPath&, const Layer&, bool, const ProgressFn&) { no_filegdb(); }
bool filegdb_layer_exists(const LayerPath&) { no_filegdb(); }
std::vector<std::string> list_filegdb_layers(const std::string&) { no_filegdb(); }

} // namespace geometron::io

#endif

namespace geometron::io {

bool filegdb_supported() {
#ifdef GEOMETRON_WITH_FILEGDB
    return true;
#else
    return false;
#endif
}

} // namespace geometron::io
