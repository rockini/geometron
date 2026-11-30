#pragma once

// Accesso ai layer indipendente dal formato.
//
// Un "percorso di layer" e':
//   - un file .shp                                   es. C:\dati\particelle.shp
//   - una tabella di una file geodatabase (.gdb)     es. C:\dati\catasto.gdb\particelle
//     anche dentro un feature dataset                es. C:\dati\catasto.gdb\catasto\particelle
//
// Il supporto FileGDB richiede la Esri File Geodatabase API e la macro
// GEOMETRON_WITH_FILEGDB in compilazione; senza, i percorsi .gdb danno un errore chiaro.

#include "shapefile_layer.h"

#include <string>
#include <vector>

namespace geometron::io {

enum class LayerFormat { Shapefile, FileGDB };

struct LayerPath {
    LayerFormat format = LayerFormat::Shapefile;
    std::string container;      // file .shp oppure cartella .gdb
    std::string table;          // per FileGDB: percorso interno, es. "\\fd\\particelle"
};

// Interpreta un percorso di layer. Lancia std::invalid_argument se non riconosciuto.
LayerPath parse_layer_path(const std::string& path);

bool filegdb_supported();

Layer load_layer(GEOSContextHandle_t ctx, const std::string& path, const ProgressFn& progress = ProgressFn());

// overwrite = false: errore se il layer di destinazione esiste gia'.
void save_layer(GEOSContextHandle_t ctx, const std::string& path, const Layer& layer, bool overwrite,
                const ProgressFn& progress = ProgressFn());

bool layer_exists(const std::string& path);

// Tabelle con geometria di una file geodatabase (percorsi interni, es. "\\particelle").
std::vector<std::string> list_filegdb_layers(const std::string& gdb_path);

// ---- implementazione FileGDB (filegdb_layer.cpp)
Layer load_filegdb(GEOSContextHandle_t ctx, const LayerPath& p, const ProgressFn& progress);
void save_filegdb(GEOSContextHandle_t ctx, const LayerPath& p, const Layer& layer, bool overwrite, const ProgressFn& progress);
bool filegdb_layer_exists(const LayerPath& p);

} // namespace geometron::io
