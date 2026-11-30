#include "info_command.h"
#include "common.h"

#include "../core/geos_context.h"
#include "../io/datasource.h"

#include <algorithm>
#include <stdexcept>

namespace geometron {

std::string InfoCommand::description() const {
    return "Mostra tipo geometrico, numero di feature, estensione, sistema di riferimento e campi.\n"
           "Per una file geodatabase (.gdb) senza nome di tabella elenca le tabelle con geometria.";
}

std::vector<ParamSpec> InfoCommand::params() const {
    std::vector<ParamSpec> p;
    {
        ParamSpec s; s.name = "input"; s.short_name = 'i'; s.kind = ParamKind::InputLayer;
        s.label = "Layer"; s.help = "layer da esaminare (anche come primo argomento)"; s.required = true;
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "check-valid"; s.short_name = 'c'; s.kind = ParamKind::Flag;
        s.label = "Verifica validita' geometrie"; s.help = "verifica la validita' delle geometrie con GEOS";
        p.push_back(s);
    }
    return p;
}

int InfoCommand::execute(const ParamValues& v, RunContext& rc) {
    const std::string path = v.get("input");

    // Solo la geodatabase: elenco delle tabelle
    {
        std::string p = path;
        while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
        if (io::extension_lower(p) == "gdb") {
            const auto names = io::list_filegdb_layers(p);
            rc.info("geodatabase: " + p);
            rc.info(strprintf("feature class (%zu):", names.size()));
            for (const auto& n : names) rc.info("  " + n);
            return 0;
        }
    }

    GeosContext ctx;
    io::Layer layer(ctx);
    {
        Phase ph(rc, "lettura", 0);
        layer = io::load_layer(ctx, path, ph.callback());
    }
    report_layer_warnings(rc, path, layer);

    // Estensione calcolata dalle geometrie (vale per tutti i formati)
    bool has_ext = false;
    double xmin = 0, ymin = 0, xmax = 0, ymax = 0;
    size_t nulls = 0;
    for (size_t i = 0; i < layer.size(); ++i) {
        const GEOSGeometry* g = layer.geometry(i);
        if (!g || GEOSisEmpty_r(ctx, g) == 1) { ++nulls; continue; }
        double a, b, c, d;
        GEOSGeom_getXMin_r(ctx, g, &a); GEOSGeom_getYMin_r(ctx, g, &b);
        GEOSGeom_getXMax_r(ctx, g, &c); GEOSGeom_getYMax_r(ctx, g, &d);
        if (!has_ext) { xmin = a; ymin = b; xmax = c; ymax = d; has_ext = true; }
        else { xmin = std::min(xmin, a); ymin = std::min(ymin, b); xmax = std::max(xmax, c); ymax = std::max(ymax, d); }
    }

    const io::LayerPath lp = io::parse_layer_path(path);
    rc.info("layer:      " + path);
    rc.info(std::string("formato:    ") + (lp.format == io::LayerFormat::FileGDB ? "file geodatabase" : "shapefile"));
    rc.info(std::string("tipo:       ") + io::shape_type_name(layer.shape_type));
    rc.info(strprintf("feature:    %zu", layer.size()));
    if (has_ext) rc.info(strprintf("estensione: x [%.6f, %.6f]  y [%.6f, %.6f]", xmin, xmax, ymin, ymax));
    if (!layer.crs_wkt.empty()) {
        std::string w = layer.crs_wkt;
        if (!rc.options.verbose && w.size() > 70) w = w.substr(0, 67) + "...";
        rc.info("riferimento: " + w);
    }
    if (lp.format == io::LayerFormat::Shapefile) rc.info(std::string("codifica:   ") + io::codepage_cpg_name(layer.codepage));
    if (layer.grid.valid)
        rc.info(strprintf("griglia:    risoluzione %g, tolleranza %g", layer.grid.xy_resolution, layer.grid.xy_tolerance));

    rc.info(strprintf("campi (%zu):", layer.attributes.fields().size()));
    for (const auto& f : layer.attributes.fields()) {
        std::string size;
        if (f.width > 0) size = f.type == io::FieldType::Real ? strprintf(" (%d.%d)", f.width, f.precision) : strprintf(" (%d)", f.width);
        rc.info(strprintf("  %-20s %s%s", f.name.c_str(), io::field_type_name(f.type), size.c_str()));
    }
    if (nulls) rc.info(strprintf("geometrie nulle o vuote: %zu", nulls));

    if (v.get_flag("check-valid")) {
        size_t invalid = 0;
        Phase ph(rc, "validita'", layer.size());
        for (size_t i = 0; i < layer.size(); ++i) {
            const GEOSGeometry* g = layer.geometry(i);
            if ((i & 255) == 0) { rc.check_cancelled(); ph.update(i); }
            if (!g) continue;
            if (GEOSisValid_r(ctx, g) != 1) {
                ++invalid;
                char* reason = GEOSisValidReason_r(ctx, g);
                rc.detail(strprintf("  feature %zu non valida: %s", i + 1, reason ? reason : "?"));
                if (reason) GEOSFree_r(ctx, reason);
            }
        }
        ph.update(layer.size());
        ph.finish();
        rc.info(strprintf("geometrie non valide: %zu", invalid));
    }
    return 0;
}

} // namespace geometron
