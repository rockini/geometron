#include "info_command.h"
#include "common.h"

#include "../core/args.h"
#include "../core/geos_context.h"
#include "../io/shapefile_layer.h"

#include <cstdio>
#include <stdexcept>

namespace geometron {

static ArgParser info_parser() {
    ArgParser p;
    p.add({ "check-valid", 'c', false, "", "verifica la validita' delle geometrie con GEOS" });
    return p;
}

std::string InfoCommand::help() const {
    return "uso: geometron info FILE.shp [opzioni]\n\n"
           "Mostra tipo geometrico, numero di feature, estensione, campi del .dbf.\n\n"
           "opzioni:\n" + info_parser().options_help();
}

int InfoCommand::run(const std::vector<std::string>& args, const GlobalOptions& global) {
    ParsedArgs a = info_parser().parse(args);
    if (a.positionals().size() != 1) throw std::invalid_argument("specificare un solo file .shp");
    const std::string path = a.positionals()[0];

    GeosContext ctx;
    io::Layer layer = io::load_shapefile(ctx, path);
    print_layer_warnings(path, layer, global);

    io::ShpReader r;
    r.open(path);
    const io::Bounds& b = r.bounds();

    std::printf("file:      %s\n", path.c_str());
    std::printf("tipo:      %s\n", io::shape_type_name(layer.shape_type));
    std::printf("feature:   %zu\n", layer.size());
    std::printf("estensione: x [%.6f, %.6f]  y [%.6f, %.6f]\n", b.xmin, b.xmax, b.ymin, b.ymax);
    if (io::shape_has_z(layer.shape_type)) std::printf("            z [%.6f, %.6f]\n", b.zmin, b.zmax);
    if (!layer.prj.empty()) std::printf("prj:       presente\n");
    if (!layer.cpg.empty()) std::printf("cpg:       %s\n", layer.cpg.c_str());

    std::printf("campi (%zu):\n", layer.attributes.fields().size());
    for (const auto& f : layer.attributes.fields())
        std::printf("  %-10s %c %3d.%d\n", f.name.c_str(), f.type, int(f.length), int(f.decimals));

    size_t nulls = 0;
    for (size_t i = 0; i < layer.size(); ++i) if (!layer.geometry(i)) ++nulls;
    if (nulls) std::printf("geometrie nulle: %zu\n", nulls);

    if (a.has("check-valid")) {
        size_t invalid = 0;
        for (size_t i = 0; i < layer.size(); ++i) {
            const GEOSGeometry* g = layer.geometry(i);
            if (!g) continue;
            if (GEOSisValid_r(ctx, g) != 1) {
                ++invalid;
                if (global.verbose) {
                    char* reason = GEOSisValidReason_r(ctx, g);
                    std::printf("  feature %zu non valida: %s\n", i + 1, reason ? reason : "?");
                    if (reason) GEOSFree_r(ctx, reason);
                }
            }
        }
        std::printf("geometrie non valide: %zu\n", invalid);
    }
    return 0;
}

} // namespace geometron
