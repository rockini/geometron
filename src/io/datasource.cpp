#include "datasource.h"
#include "file_util.h"

#include <cctype>
#include <stdexcept>

namespace geometron::io {

static std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

LayerPath parse_layer_path(const std::string& path_in) {
    if (path_in.empty()) throw std::invalid_argument("percorso di layer vuoto");
    std::string path = path_in;
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.pop_back();

    // Cerca un componente che termina con ".gdb"
    size_t start = 0;
    while (start < path.size()) {
        size_t sep = path.find_first_of("/\\", start);
        const size_t end = sep == std::string::npos ? path.size() : sep;
        const std::string comp = path.substr(start, end - start);
        if (comp.size() > 4 && lower(comp.substr(comp.size() - 4)) == ".gdb") {
            LayerPath lp;
            lp.format = LayerFormat::FileGDB;
            lp.container = path.substr(0, end);
            std::string rest = end < path.size() ? path.substr(end + 1) : std::string();
            if (rest.empty())
                throw std::invalid_argument("indicare anche la tabella dentro la geodatabase, es. " + lp.container + "\\nome_tabella");
            lp.table = "\\";
            for (char c : rest) lp.table += (c == '/' ? '\\' : c);
            return lp;
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }

    LayerPath lp;
    lp.format = LayerFormat::Shapefile;
    lp.container = path;
    const std::string ext = extension_lower(path);
    if (ext.empty()) lp.container = path + ".shp";
    else if (ext != "shp")
        throw std::invalid_argument("formato non supportato: '" + path_in + "' (usare .shp oppure una tabella di una .gdb)");
    return lp;
}

Layer load_layer(GEOSContextHandle_t ctx, const std::string& path, const ProgressFn& progress) {
    const LayerPath lp = parse_layer_path(path);
    if (lp.format == LayerFormat::FileGDB) return load_filegdb(ctx, lp, progress);
    return load_shapefile(ctx, lp.container, progress);
}

bool layer_exists(const std::string& path) {
    const LayerPath lp = parse_layer_path(path);
    if (lp.format == LayerFormat::FileGDB) return filegdb_layer_exists(lp);
    return file_exists(lp.container);
}

void save_layer(GEOSContextHandle_t ctx, const std::string& path, const Layer& layer, bool overwrite, const ProgressFn& progress) {
    const LayerPath lp = parse_layer_path(path);
    if (lp.format == LayerFormat::FileGDB) { save_filegdb(ctx, lp, layer, overwrite, progress); return; }
    if (!overwrite && file_exists(lp.container))
        throw std::runtime_error("il file di output esiste gia': " + lp.container + " (usare --overwrite / -y per sovrascriverlo)");
    save_shapefile(ctx, lp.container, layer, progress);
}

} // namespace geometron::io
