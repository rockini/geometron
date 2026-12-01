#include "shp_file.h"
#include "byte_order.h"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace geometron::io {

namespace {

constexpr int32_t kFileCode = 9994;
constexpr int32_t kVersion = 1000;
constexpr size_t kHeaderSize = 100;

[[noreturn]] void fail(const std::string& msg) { throw std::runtime_error(msg); }

void expand(Bounds& b, bool& has, double x, double y) {
    if (!has) { b.xmin = b.xmax = x; b.ymin = b.ymax = y; has = true; return; }
    b.xmin = std::min(b.xmin, x); b.xmax = std::max(b.xmax, x);
    b.ymin = std::min(b.ymin, y); b.ymax = std::max(b.ymax, y);
}

bool is_m_nodata(double m) { return !(m > -1e38); }   // anche NaN

void read_m_block(ByteReader& r, size_t n, ShpRecord& rec, bool optional) {
    // Nei tipi Z la parte M e' opzionale: c'e' solo se restano abbastanza byte.
    if (optional && r.remaining() < 16 + 8 * n) return;
    r.skip(16);                                 // range M
    rec.m.resize(n);
    for (size_t i = 0; i < n; ++i) rec.m[i] = r.f64_le();
}

void read_z_block(ByteReader& r, size_t n, ShpRecord& rec) {
    r.skip(16);                                 // range Z
    rec.z.resize(n);
    for (size_t i = 0; i < n; ++i) rec.z[i] = r.f64_le();
}

void read_points(ByteReader& r, size_t n, ShpRecord& rec) {
    rec.points.resize(n);
    for (auto& p : rec.points) { p.x = r.f64_le(); p.y = r.f64_le(); }
}

} // namespace

ShapeFamily shape_family(ShapeType t) {
    switch (t) {
    case ShapeType::Null: return ShapeFamily::Null;
    case ShapeType::Point: case ShapeType::PointZ: case ShapeType::PointM: return ShapeFamily::Point;
    case ShapeType::PolyLine: case ShapeType::PolyLineZ: case ShapeType::PolyLineM: return ShapeFamily::PolyLine;
    case ShapeType::Polygon: case ShapeType::PolygonZ: case ShapeType::PolygonM: return ShapeFamily::Polygon;
    case ShapeType::MultiPoint: case ShapeType::MultiPointZ: case ShapeType::MultiPointM: return ShapeFamily::MultiPoint;
    case ShapeType::MultiPatch: return ShapeFamily::MultiPatch;
    }
    return ShapeFamily::Unknown;
}

bool shape_has_z(ShapeType t) {
    return t == ShapeType::PointZ || t == ShapeType::PolyLineZ || t == ShapeType::PolygonZ ||
           t == ShapeType::MultiPointZ || t == ShapeType::MultiPatch;
}

bool shape_has_m(ShapeType t) {
    return shape_has_z(t) || t == ShapeType::PointM || t == ShapeType::PolyLineM ||
           t == ShapeType::PolygonM || t == ShapeType::MultiPointM;
}

bool shape_type_valid(int32_t t) {
    switch (t) {
    case 0: case 1: case 3: case 5: case 8: case 11: case 13: case 15: case 18:
    case 21: case 23: case 25: case 28: case 31: return true;
    default: return false;
    }
}

const char* shape_type_name(ShapeType t) {
    switch (t) {
    case ShapeType::Null: return "Null";
    case ShapeType::Point: return "Point";
    case ShapeType::PolyLine: return "PolyLine";
    case ShapeType::Polygon: return "Polygon";
    case ShapeType::MultiPoint: return "MultiPoint";
    case ShapeType::PointZ: return "PointZ";
    case ShapeType::PolyLineZ: return "PolyLineZ";
    case ShapeType::PolygonZ: return "PolygonZ";
    case ShapeType::MultiPointZ: return "MultiPointZ";
    case ShapeType::PointM: return "PointM";
    case ShapeType::PolyLineM: return "PolyLineM";
    case ShapeType::PolygonM: return "PolygonM";
    case ShapeType::MultiPointM: return "MultiPointM";
    case ShapeType::MultiPatch: return "MultiPatch";
    }
    return "Unknown";
}

ShapeType make_shape_type(ShapeFamily f, bool z) {
    switch (f) {
    case ShapeFamily::Point: return z ? ShapeType::PointZ : ShapeType::Point;
    case ShapeFamily::PolyLine: return z ? ShapeType::PolyLineZ : ShapeType::PolyLine;
    case ShapeFamily::Polygon: return z ? ShapeType::PolygonZ : ShapeType::Polygon;
    case ShapeFamily::MultiPoint: return z ? ShapeType::MultiPointZ : ShapeType::MultiPoint;
    default: return ShapeType::Null;
    }
}

// ----------------------------------------------------------------- ShpReader

void ShpReader::open(const std::string& shp_path) {
    close();
    path_ = shp_path;
    if (!shp_.open(shp_path, "rb")) fail("impossibile aprire " + shp_path);
    file_size_ = shp_.size();
    if (file_size_ < static_cast<int64_t>(kHeaderSize)) fail("file troppo corto: " + shp_path);

    uint8_t h[kHeaderSize];
    shp_.read_exact(h, kHeaderSize);
    if (read_i32_be(h) != kFileCode) fail("header non valido (file code) in " + shp_path);
    int32_t t = read_i32_le(h + 32);
    if (!shape_type_valid(t)) fail("tipo di shape non valido (" + std::to_string(t) + ") in " + shp_path);
    type_ = static_cast<ShapeType>(t);
    bounds_.xmin = read_f64_le(h + 36);
    bounds_.ymin = read_f64_le(h + 44);
    bounds_.xmax = read_f64_le(h + 52);
    bounds_.ymax = read_f64_le(h + 60);
    bounds_.zmin = read_f64_le(h + 68);
    bounds_.zmax = read_f64_le(h + 76);
    bounds_.mmin = read_f64_le(h + 84);
    bounds_.mmax = read_f64_le(h + 92);

    std::string shx = find_sibling(shp_path, "shx");
    if (!shx.empty()) read_index(shx);
    else scan_offsets();
}

void ShpReader::close() {
    shp_.close();
    offsets_.clear();
    cur_pos_ = -1;
    used_index_ = false;
    type_ = ShapeType::Null;
    bounds_ = Bounds();
}

void ShpReader::read_index(const std::string& shx_path) {
    File shx;
    if (!shx.open(shx_path, "rb")) fail("impossibile aprire " + shx_path);
    int64_t size = shx.size();
    if (size < static_cast<int64_t>(kHeaderSize)) fail("file indice troppo corto: " + shx_path);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    shx.read_exact(data.data(), data.size());
    if (read_i32_be(data.data()) != kFileCode) fail("header non valido in " + shx_path);

    size_t n = (data.size() - kHeaderSize) / 8;
    offsets_.resize(n);
    for (size_t i = 0; i < n; ++i) {
        int64_t off = int64_t(read_i32_be(&data[kHeaderSize + i * 8])) * 2;
        if (off < static_cast<int64_t>(kHeaderSize) || off + 8 > file_size_)
            fail("offset non valido nel record " + std::to_string(i + 1) + " di " + shx_path);
        offsets_[i] = off;
    }
    used_index_ = true;
}

void ShpReader::scan_offsets() {
    // Senza .shx: si scorrono gli header dei record (come la modalita' "lazy" dell'originale).
    offsets_.clear();
    int64_t pos = kHeaderSize;
    uint8_t rh[8];
    while (pos + 8 <= file_size_) {
        shp_.seek(pos);
        shp_.read_exact(rh, 8);
        int64_t len = int64_t(read_i32_be(rh + 4)) * 2;
        if (len < 4 || pos + 8 + len > file_size_) break;
        offsets_.push_back(pos);
        pos += 8 + len;
    }
    cur_pos_ = -1;
    used_index_ = false;
}

void ShpReader::read(size_t i, ShpRecord& rec) {
    if (i >= offsets_.size()) fail("indice di record fuori intervallo");
    rec.clear();

    uint8_t rh[8];
    if (cur_pos_ != offsets_[i]) shp_.seek(offsets_[i]);   // lettura sequenziale: niente seek
    cur_pos_ = -1;
    shp_.read_exact(rh, 8);
    int64_t len = int64_t(read_i32_be(rh + 4)) * 2;
    if (len < 4 || offsets_[i] + 8 + len > file_size_)
        fail("lunghezza non valida per il record " + std::to_string(i + 1) + " in " + path_);
    buffer_.resize(static_cast<size_t>(len));
    shp_.read_exact(buffer_.data(), buffer_.size());
    cur_pos_ = offsets_[i] + 8 + len;

    try {
        decode_shape(buffer_.data(), buffer_.size(), rec);
    }
    catch (const std::runtime_error& e) {
        fail("record " + std::to_string(i + 1) + " di " + path_ + ": " + e.what());
    }
}

// ------------------------------------------------------- codifica/decodifica

void decode_shape(const uint8_t* data, size_t size, ShpRecord& rec, bool* has_curves) {
    rec.clear();
    if (has_curves) *has_curves = false;
    ByteReader r(data, size);
    const int32_t raw = r.i32_le();
    const uint32_t uraw = static_cast<uint32_t>(raw);

    // Tipo: standard shapefile, tipi estesi Esri (Z senza M) o tipi "generali"
    // FileGDB (50..53) con i flag nei bit alti.
    ShapeFamily fam = ShapeFamily::Unknown;
    bool z = false, m = false, m_optional = false;
    const int32_t base = static_cast<int32_t>(uraw & 0x00FFFFFFu);
    if (base >= 50 && base <= 54) {
        fam = base == 50 ? ShapeFamily::PolyLine : base == 51 ? ShapeFamily::Polygon
            : base == 52 ? ShapeFamily::Point : base == 53 ? ShapeFamily::MultiPoint : ShapeFamily::MultiPatch;
        z = (uraw & 0x80000000u) != 0;
        m = (uraw & 0x40000000u) != 0;
        if (has_curves) *has_curves = (uraw & 0x20000000u) != 0;
    }
    else {
        switch (raw) {
        case 9:  fam = ShapeFamily::Point; z = true; break;          // PointZ senza M (Esri)
        case 10: fam = ShapeFamily::PolyLine; z = true; break;
        case 19: fam = ShapeFamily::Polygon; z = true; break;
        case 20: fam = ShapeFamily::MultiPoint; z = true; break;
        default:
            if (!shape_type_valid(raw)) fail("tipo di shape non valido: " + std::to_string(raw));
            fam = shape_family(static_cast<ShapeType>(raw));
            z = shape_has_z(static_cast<ShapeType>(raw));
            m = shape_has_m(static_cast<ShapeType>(raw));
            m_optional = z;                                         // nei tipi Z la M e' opzionale
        }
    }
    if (fam == ShapeFamily::Null) { rec.type = ShapeType::Null; return; }
    if (fam == ShapeFamily::MultiPatch || fam == ShapeFamily::Unknown)
        fail("tipo di shape non supportato: " + std::to_string(raw));
    rec.type = make_shape_type(fam, z);

    switch (fam) {
    case ShapeFamily::Point:
        read_points(r, 1, rec);
        if (z) rec.z.push_back(r.f64_le());
        if (m && (!m_optional || r.remaining() >= 8)) rec.m.push_back(r.f64_le());
        break;

    case ShapeFamily::MultiPoint: {
        r.skip(32);                                         // bbox
        int32_t n = r.i32_le();
        if (n < 0 || size_t(n) * 16 > r.remaining()) fail("numero di punti non valido");
        read_points(r, size_t(n), rec);
        if (z) read_z_block(r, size_t(n), rec);
        if (m) read_m_block(r, size_t(n), rec, true);
        break;
    }

    case ShapeFamily::PolyLine:
    case ShapeFamily::Polygon: {
        r.skip(32);                                         // bbox
        int32_t np = r.i32_le();
        int32_t n = r.i32_le();
        if (np < 0 || n < 0 || size_t(np) * 4 + size_t(n) * 16 > r.remaining())
            fail("numero di parti/punti non valido");
        rec.parts.resize(size_t(np));
        for (auto& p : rec.parts) p = r.i32_le();
        for (size_t k = 0; k < rec.parts.size(); ++k) {
            if (rec.parts[k] < 0 || rec.parts[k] > n || (k > 0 && rec.parts[k] < rec.parts[k - 1]))
                fail("indici di parte non validi");
        }
        if (np > 0 && rec.parts[0] != 0) fail("la prima parte non inizia dal punto 0");
        read_points(r, size_t(n), rec);
        if (z) read_z_block(r, size_t(n), rec);
        if (m) read_m_block(r, size_t(n), rec, true);
        // Eventuali curve (FileGDB) seguono: vengono ignorate, restano i vertici.
        break;
    }

    default:
        fail("tipo di shape non supportato: " + std::to_string(raw));
    }
}

void encode_shape(const ShpRecord& rec, ByteWriter& c, bool esri_z_without_m) {
    const bool z = shape_has_z(rec.type);
    const bool m_type = shape_has_m(rec.type) && !z;   // tipi M puri: la M e' obbligatoria
    const size_t n = rec.points.size();
    if (z && rec.z.size() != n) fail("numero di valori Z diverso dal numero di punti");
    const bool write_m = !esri_z_without_m && (m_type || (z && rec.m.size() == n && n > 0));
    const ShapeFamily fam = shape_family(rec.type);

    auto m_at = [&](size_t i) { return i < rec.m.size() ? rec.m[i] : 0.0; };

    int32_t code = static_cast<int32_t>(rec.type);
    if (esri_z_without_m && z) {
        switch (fam) {
        case ShapeFamily::Point: code = 9; break;
        case ShapeFamily::PolyLine: code = 10; break;
        case ShapeFamily::Polygon: code = 19; break;
        case ShapeFamily::MultiPoint: code = 20; break;
        default: break;
        }
    }
    c.i32_le(code);

    Bounds rb;
    bool rhas = false;
    for (const auto& p : rec.points) expand(rb, rhas, p.x, p.y);
    double zmin = 0, zmax = 0, mmin = 0, mmax = 0;
    bool mhas = false;
    for (size_t i = 0; i < rec.z.size(); ++i) {
        if (i == 0) zmin = zmax = rec.z[i];
        else { zmin = std::min(zmin, rec.z[i]); zmax = std::max(zmax, rec.z[i]); }
    }
    if (write_m) {
        for (size_t i = 0; i < n; ++i) {
            double mv = m_at(i);
            if (is_m_nodata(mv)) continue;
            if (!mhas) { mmin = mmax = mv; mhas = true; }
            else { mmin = std::min(mmin, mv); mmax = std::max(mmax, mv); }
        }
    }

    switch (fam) {
    case ShapeFamily::Null:
        break;

    case ShapeFamily::Point:
        if (n != 1) fail("un record Point deve avere esattamente un punto");
        c.f64_le(rec.points[0].x);
        c.f64_le(rec.points[0].y);
        if (z) c.f64_le(rec.z[0]);
        if (rec.type == ShapeType::PointZ && !esri_z_without_m) c.f64_le(m_at(0));   // la M di PointZ e' obbligatoria
        else if (rec.type == ShapeType::PointM) c.f64_le(m_at(0));
        break;

    case ShapeFamily::MultiPoint:
    case ShapeFamily::PolyLine:
    case ShapeFamily::Polygon: {
        c.f64_le(rb.xmin); c.f64_le(rb.ymin); c.f64_le(rb.xmax); c.f64_le(rb.ymax);
        if (fam != ShapeFamily::MultiPoint) {
            if (rec.parts.empty() && n > 0) fail("record con punti ma senza parti");
            c.i32_le(static_cast<int32_t>(rec.parts.size()));
        }
        c.i32_le(static_cast<int32_t>(n));
        if (fam != ShapeFamily::MultiPoint)
            for (int32_t p : rec.parts) c.i32_le(p);
        for (const auto& p : rec.points) { c.f64_le(p.x); c.f64_le(p.y); }
        if (z) {
            c.f64_le(zmin); c.f64_le(zmax);         // range Z come double (bug dell'originale: int32)
            for (double v : rec.z) c.f64_le(v);
        }
        if (write_m) {
            c.f64_le(mmin); c.f64_le(mmax);
            for (size_t i = 0; i < n; ++i) c.f64_le(m_at(i));
        }
        break;
    }

    default:
        fail(std::string("tipo di shape non supportato in scrittura: ") + shape_type_name(rec.type));
    }
}

// ----------------------------------------------------------------- ShpWriter

ShpWriter::~ShpWriter() {
    try { close(); }
    catch (...) {}
}

void ShpWriter::write_header(File& f, int64_t file_bytes) {
    uint8_t h[kHeaderSize] = {};
    write_i32_be(h, kFileCode);
    write_i32_be(h + 24, static_cast<int32_t>(file_bytes / 2));
    write_i32_le(h + 28, kVersion);
    write_i32_le(h + 32, static_cast<int32_t>(type_));
    write_f64_le(h + 36, bounds_.xmin);
    write_f64_le(h + 44, bounds_.ymin);
    write_f64_le(h + 52, bounds_.xmax);
    write_f64_le(h + 60, bounds_.ymax);
    write_f64_le(h + 68, bounds_.zmin);
    write_f64_le(h + 76, bounds_.zmax);
    write_f64_le(h + 84, bounds_.mmin);
    write_f64_le(h + 92, bounds_.mmax);
    f.seek(0);
    f.write(h, kHeaderSize);
}

void ShpWriter::create(const std::string& shp_path, ShapeType type) {
    close();
    if (type == ShapeType::Null || type == ShapeType::MultiPatch)
        fail(std::string("tipo di shape non supportato in scrittura: ") + shape_type_name(type));
    type_ = type;
    bounds_ = Bounds();
    has_bounds_ = has_m_bounds_ = false;
    count_ = 0;

    std::string shx_path = change_extension(shp_path, "shx");
    if (!shp_.open(shp_path, "wb")) fail("impossibile creare " + shp_path);
    if (!shx_.open(shx_path, "wb")) { shp_.close(); fail("impossibile creare " + shx_path); }

    // Header provvisori, riscritti in close().
    write_header(shp_, kHeaderSize);
    write_header(shx_, kHeaderSize);
    shp_.seek(kHeaderSize);
    shx_.seek(kHeaderSize);
    shp_pos_ = kHeaderSize;
}

void ShpWriter::write(const ShpRecord& rec) {
    if (!shp_.is_open()) fail("ShpWriter: file non aperto");
    if (rec.type != ShapeType::Null && rec.type != type_)
        fail(std::string("tipo di record ") + shape_type_name(rec.type) + " diverso dal tipo del file " + shape_type_name(type_));

    ByteWriter c;
    encode_shape(rec, c, false);

    // Bounding box del record (per l'header del file)
    const bool z = shape_has_z(rec.type);
    const size_t n = rec.points.size();
    Bounds rb;
    bool rhas = false;
    for (const auto& p : rec.points) expand(rb, rhas, p.x, p.y);
    double zmin = 0, zmax = 0, mmin = 0, mmax = 0;
    bool mhas = false;
    for (size_t i = 0; i < rec.z.size(); ++i) {
        if (i == 0) zmin = zmax = rec.z[i];
        else { zmin = std::min(zmin, rec.z[i]); zmax = std::max(zmax, rec.z[i]); }
    }
    for (size_t i = 0; i < rec.m.size() && i < n; ++i) {
        const double mv = rec.m[i];
        if (is_m_nodata(mv)) continue;
        if (!mhas) { mmin = mmax = mv; mhas = true; }
        else { mmin = std::min(mmin, mv); mmax = std::max(mmax, mv); }
    }

    const int32_t content_words = static_cast<int32_t>(c.size() / 2);
    ++count_;

    uint8_t rh[8];
    write_i32_be(rh, static_cast<int32_t>(count_));
    write_i32_be(rh + 4, content_words);
    shp_.write(rh, 8);
    shp_.write(c.data().data(), c.size());

    uint8_t ix[8];
    write_i32_be(ix, static_cast<int32_t>(shp_pos_ / 2));
    write_i32_be(ix + 4, content_words);
    shx_.write(ix, 8);

    shp_pos_ += 8 + static_cast<int64_t>(c.size());

    // Bounding box del file
    if (rhas) {
        if (!has_bounds_) {
            bounds_.xmin = rb.xmin; bounds_.ymin = rb.ymin; bounds_.xmax = rb.xmax; bounds_.ymax = rb.ymax;
            if (z) { bounds_.zmin = zmin; bounds_.zmax = zmax; }
            has_bounds_ = true;
        }
        else {
            bounds_.xmin = std::min(bounds_.xmin, rb.xmin); bounds_.ymin = std::min(bounds_.ymin, rb.ymin);
            bounds_.xmax = std::max(bounds_.xmax, rb.xmax); bounds_.ymax = std::max(bounds_.ymax, rb.ymax);
            if (z) { bounds_.zmin = std::min(bounds_.zmin, zmin); bounds_.zmax = std::max(bounds_.zmax, zmax); }
        }
    }
    if (mhas) {
        if (!has_m_bounds_) { bounds_.mmin = mmin; bounds_.mmax = mmax; has_m_bounds_ = true; }
        else { bounds_.mmin = std::min(bounds_.mmin, mmin); bounds_.mmax = std::max(bounds_.mmax, mmax); }
    }
}

void ShpWriter::close() {
    if (!shp_.is_open()) return;
    const int64_t shx_bytes = static_cast<int64_t>(kHeaderSize + 8 * count_);
    write_header(shp_, shp_pos_);
    write_header(shx_, shx_bytes);
    shp_.close();
    shx_.close();
}

} // namespace geometron::io
