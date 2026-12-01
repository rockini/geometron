#pragma once

// Lettura/scrittura a basso livello dei file .shp/.shx (ESRI Shapefile Technical Description, 1998).
//
// Ispirato alla libreria rc_shp di Claudio Rocchini, riscritto con queste correzioni:
//  - content_length dei tipi Z calcolato con double per il range z (l'originale usava int32);
//  - PointZ contiene anche la M (x, y, z, m: 36 byte di contenuto), come da specifica;
//  - letture con controllo dei limiti: un file troncato non causa letture fuori buffer;
//  - controllo di tutti i fopen/fread/fwrite (errori come eccezioni con messaggio);
//  - .shx opzionale in lettura: se manca, gli offset si ricostruiscono scorrendo il .shp;
//  - nessun exit() dentro la libreria; tipi non supportati -> eccezione;
//  - gestione corretta di parti multiple e dei campi M opzionali nei tipi Z.
//
// Questo modulo non conosce GEOS: lavora su record "grezzi". La conversione
// da/verso geometrie GEOS e' in shapefile_layer.{h,cpp}.

#include "file_util.h"

#include <cstdint>
#include <string>
#include <vector>

namespace geometron::io {

enum class ShapeType : int32_t {
    Null = 0,
    Point = 1, PolyLine = 3, Polygon = 5, MultiPoint = 8,
    PointZ = 11, PolyLineZ = 13, PolygonZ = 15, MultiPointZ = 18,
    PointM = 21, PolyLineM = 23, PolygonM = 25, MultiPointM = 28,
    MultiPatch = 31
};

// Famiglia geometrica indipendente da Z/M.
enum class ShapeFamily { Null, Point, PolyLine, Polygon, MultiPoint, MultiPatch, Unknown };

ShapeFamily shape_family(ShapeType t);
bool shape_has_z(ShapeType t);
bool shape_has_m(ShapeType t);   // vero per i tipi M e Z (nei Z la M e' opzionale)
bool shape_type_valid(int32_t t);
const char* shape_type_name(ShapeType t);
ShapeType make_shape_type(ShapeFamily f, bool z);   // tipo 2D o Z della famiglia

struct Point2 {
    double x = 0, y = 0;
};

struct Bounds {
    double xmin = 0, ymin = 0, xmax = 0, ymax = 0;
    double zmin = 0, zmax = 0, mmin = 0, mmax = 0;
};

struct ShpRecord {
    ShapeType type = ShapeType::Null;
    std::vector<int32_t> parts;     // indice del primo punto di ciascuna parte (PolyLine/Polygon)
    std::vector<Point2> points;     // per i Point: un solo elemento
    std::vector<double> z;          // vuoto se il tipo non ha Z
    std::vector<double> m;          // vuoto se il tipo non ha M o se la M opzionale e' assente

    void clear() { type = ShapeType::Null; parts.clear(); points.clear(); z.clear(); m.clear(); }
    size_t part_begin(size_t i) const { return static_cast<size_t>(parts[i]); }
    size_t part_end(size_t i) const { return i + 1 < parts.size() ? static_cast<size_t>(parts[i + 1]) : points.size(); }
};

class ByteWriter;

// Decodifica il contenuto binario di una shape (record shp senza header, oppure
// ShapeBuffer FileGDB). Gestisce anche i tipi estesi Esri (Z senza M: 9, 10, 19, 20)
// e i tipi "generali" FileGDB (50..53 con flag Z/M/curve). Le curve sono ignorate
// (restano i vertici); has_curves lo segnala. Lancia std::runtime_error.
void decode_shape(const uint8_t* data, size_t size, ShpRecord& rec, bool* has_curves = nullptr);

// Codifica una shape. esri_z_without_m: per i tipi Z usa i codici estesi Esri senza M
// (formato preferito dalle FileGDB con geometrie Z).
void encode_shape(const ShpRecord& rec, ByteWriter& out, bool esri_z_without_m);

class ShpReader {
public:
    // Apre il .shp; usa il .shx se presente. Lancia std::runtime_error.
    void open(const std::string& shp_path);
    void close();

    ShapeType shape_type() const { return type_; }
    const Bounds& bounds() const { return bounds_; }
    size_t record_count() const { return offsets_.size(); }
    bool used_index() const { return used_index_; }

    // Legge il record i (0-based). Lancia std::runtime_error se corrotto.
    void read(size_t i, ShpRecord& rec);

private:
    void read_index(const std::string& shx_path);
    void scan_offsets();

    File shp_;
    std::string path_;
    ShapeType type_ = ShapeType::Null;
    Bounds bounds_;
    int64_t file_size_ = 0;
    bool used_index_ = false;
    std::vector<int64_t> offsets_;      // offset in byte dell'header del record
    std::vector<uint8_t> buffer_;
    int64_t cur_pos_ = -1;              // posizione corrente nel .shp (evita seek inutili)
};

class ShpWriter {
public:
    ~ShpWriter();

    // Crea .shp e .shx. type deve essere un tipo concreto (non Null).
    void create(const std::string& shp_path, ShapeType type);
    // Scrive un record: il tipo deve essere quello del file oppure Null.
    void write(const ShpRecord& rec);
    // Aggiorna gli header (lunghezze e bbox) e chiude i file.
    void close();

    size_t record_count() const { return count_; }

private:
    void write_header(File& f, int64_t file_bytes);

    File shp_, shx_;
    ShapeType type_ = ShapeType::Null;
    Bounds bounds_;
    bool has_bounds_ = false;
    bool has_m_bounds_ = false;
    size_t count_ = 0;
    int64_t shp_pos_ = 0;
};

} // namespace geometron::io
