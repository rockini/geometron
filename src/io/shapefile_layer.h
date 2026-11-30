#pragma once

// Layer vettoriale = geometrie GEOS + tabella attributi, letto/scritto da shapefile.
//
// Conversioni (solo API C di GEOS):
//   Point/PointZ          <-> Point
//   MultiPoint            <-> MultiPoint
//   PolyLine (1 parte)    <-> LineString,  (n parti) <-> MultiLineString
//   Polygon               <-> Polygon / MultiPolygon
//
// Poligoni: nello shapefile gli anelli esterni sono in senso orario e i buchi in
// senso antiorario, tutti in un'unica lista di "parti". In lettura ogni buco viene
// assegnato al piu' piccolo anello esterno che lo contiene (l'originale non
// distingueva i poligoni multipli); in scrittura l'orientamento viene forzato
// (esterni orari, buchi antiorari) qualunque sia quello della geometria GEOS.
//
// I valori M sono ignorati (in scrittura i tipi M diventano 2D).

#include "dbf_file.h"
#include "shp_file.h"

#include <geos_c.h>

#include <functional>
#include <string>
#include <vector>

namespace geometron::io {

class Layer {
public:
    explicit Layer(GEOSContextHandle_t ctx) : ctx_(ctx) {}
    ~Layer();
    Layer(const Layer&) = delete;
    Layer& operator=(const Layer&) = delete;
    Layer(Layer&& o) noexcept;
    Layer& operator=(Layer&& o) noexcept;

    GEOSContextHandle_t context() const { return ctx_; }

    ShapeType shape_type = ShapeType::Null;
    DbfTable attributes;
    std::string prj;                        // contenuto del .prj (se presente)
    std::string cpg;                        // contenuto del .cpg (se presente)
    std::vector<std::string> warnings;      // avvisi raccolti in lettura

    size_t size() const { return geoms_.size(); }
    // Puo' essere nullptr (shape Null). La geometria resta di proprieta' del layer.
    const GEOSGeometry* geometry(size_t i) const { return geoms_[i]; }
    // Sostituisce la geometria i (il layer ne prende la proprieta', la vecchia viene distrutta).
    void set_geometry(size_t i, GEOSGeometry* g);
    // Aggiunge una feature con riga attributi vuota. Ritorna l'indice.
    size_t add_feature(GEOSGeometry* g);
    // Aggiunge una geometria senza toccare gli attributi (uso interno in lettura).
    void push_geometry(GEOSGeometry* g) { geoms_.push_back(g); }

    // Copia schema attributi, righe, prj e cpg da un altro layer (geometrie escluse).
    void copy_attributes_from(const Layer& other);

private:
    void clear();
    GEOSContextHandle_t ctx_;
    std::vector<GEOSGeometry*> geoms_;
};

// Callback di avanzamento: (elementi elaborati, totale). Chiamata periodicamente.
using ProgressFn = std::function<void(size_t done, size_t total)>;

// Carica uno shapefile (.shp + .shx opzionale + .dbf opzionale + .prj/.cpg).
// Lancia std::runtime_error.
Layer load_shapefile(GEOSContextHandle_t ctx, const std::string& shp_path, const ProgressFn& progress = ProgressFn());

// Salva un layer. Il tipo scritto e' quello 2D/Z della famiglia di layer.shape_type.
// Scrive .shp, .shx, .dbf e (se presenti) .prj e .cpg. Lancia std::runtime_error.
void save_shapefile(GEOSContextHandle_t ctx, const std::string& shp_path, const Layer& layer,
                    const ProgressFn& progress = ProgressFn());

// Conversioni singole (utili anche ai comandi).
// Ritorna nullptr per i record Null o privi di parti valide; aggiunge avvisi in warnings.
GEOSGeometry* record_to_geos(GEOSContextHandle_t ctx, const ShpRecord& rec, std::vector<std::string>* warnings);
// Converte una geometria nel record del tipo indicato. g == nullptr o vuota -> record Null.
void geos_to_record(GEOSContextHandle_t ctx, const GEOSGeometry* g, ShapeType type, ShpRecord& rec);

} // namespace geometron::io
