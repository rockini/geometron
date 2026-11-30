#include "snap_command.h"
#include "common.h"

#include "../algo/line_snapper.h"
#include "../core/args.h"
#include "../core/geos_context.h"
#include "../io/shapefile_layer.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace geometron {

namespace {

enum class InvalidPolicy { Keep, Revert, Fix };

ArgParser snap_parser() {
    ArgParser p;
    p.add({ "lines", 'l', true, "FILE.shp", "layer lineare di riferimento (PolyLine)", true });
    p.add({ "polygons", 'p', true, "FILE.shp", "layer poligonale da modificare (Polygon)", true });
    p.add({ "output", 'o', true, "FILE.shp", "shapefile di output (attributi dei poligoni preservati)", true });
    p.add({ "tolerance", 't', true, "DIST", "distanza massima di ricerca, nelle unita' del layer", true });
    p.add({ "on-invalid", 0, true, "keep|revert|fix",
            "geometria non valida dopo lo snap: keep (default), revert = originale, fix = GEOSMakeValid" });
    return p;
}

InvalidPolicy parse_policy(const std::string& s) {
    if (s.empty() || s == "keep") return InvalidPolicy::Keep;
    if (s == "revert") return InvalidPolicy::Revert;
    if (s == "fix") return InvalidPolicy::Fix;
    throw std::invalid_argument("valore non valido per --on-invalid: '" + s + "' (keep, revert, fix)");
}

struct FeatureResult {
    GEOSGeometry* geom = nullptr;   // nuova geometria (nullptr = invariata)
    bool invalid = false;           // risultato non valido secondo GEOS
    bool reverted = false;
    bool fixed = false;
    std::string error;
};

} // namespace

std::string SnapCommand::help() const {
    return "uso: geometron snap --lines L.shp --polygons P.shp --tolerance T --output OUT.shp [opzioni]\n\n"
           "Per ogni poligono, i tratti di bordo che distano meno di T da una linea vengono\n"
           "sostituiti dalla sequenza di vertici della linea: dopo l'operazione il bordo coincide\n"
           "esattamente con la linea e i suoi vertici sono quelli della linea.\n"
           "I poligoni sono elaborati in parallelo (OpenMP, un contesto GEOS per thread).\n\n"
           "opzioni:\n" + snap_parser().options_help() +
           "\nopzioni globali utili: -j N (numero di thread), -v (dettagli), -q (silenzioso)\n";
}

int SnapCommand::run(const std::vector<std::string>& args, const GlobalOptions& global) {
    const ParsedArgs a = snap_parser().parse(args);
    if (!a.positionals().empty()) throw std::invalid_argument("argomento inatteso: " + a.positionals()[0]);
    const std::string lines_path = a.get("lines");
    const std::string polys_path = a.get("polygons");
    const std::string out_path = a.get("output");
    const double tol = a.get_double("tolerance", 0.0);
    const InvalidPolicy policy = parse_policy(a.get("on-invalid"));
    if (!(tol > 0)) throw std::invalid_argument("--tolerance deve essere > 0");

    const auto t0 = std::chrono::steady_clock::now();
    GeosContext ctx;

    // 1. Caricamento
    io::Layer lines_layer(ctx);
    {
        ProgressReporter pr(global, "lettura linee", 0);
        lines_layer = io::load_shapefile(ctx, lines_path, pr.callback());
    }
    print_layer_warnings(lines_path, lines_layer, global);
    if (io::shape_family(lines_layer.shape_type) != io::ShapeFamily::PolyLine)
        throw std::runtime_error(lines_path + ": atteso un layer lineare, trovato " + io::shape_type_name(lines_layer.shape_type));

    io::Layer polys(ctx);
    {
        ProgressReporter pr(global, "lettura poligoni", 0);
        polys = io::load_shapefile(ctx, polys_path, pr.callback());
    }
    print_layer_warnings(polys_path, polys, global);
    if (io::shape_family(polys.shape_type) != io::ShapeFamily::Polygon)
        throw std::runtime_error(polys_path + ": atteso un layer poligonale, trovato " + io::shape_type_name(polys.shape_type));

    // 2. Indice spaziale delle linee (unico, in sola lettura, condiviso dai thread)
    const auto t_idx = std::chrono::steady_clock::now();
    algo::LineIndex index(algo::extract_lines(ctx, lines_layer), tol);
    size_t line_vertices = 0;
    for (const auto& l : index.lines()) line_vertices += l.pts.size();
    verbose_log(global, "[indice linee] %zu linee, %zu vertici, %.2f s\n", index.lines().size(), line_vertices,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t_idx).count());
    GEOMETRON_LOG(global, "linee: %zu (da %zu feature), poligoni: %zu, tolleranza: %g\n",
                  index.lines().size(), lines_layer.size(), polys.size(), tol);

    // 3. Elaborazione parallela: ogni thread ha il proprio contesto GEOS.
    const int nthreads = configure_threads(global);
    const int n = static_cast<int>(polys.size());
    std::vector<FeatureResult> results(polys.size());
    algo::SnapStats stats;
    std::string fatal;
    std::atomic<size_t> done{ 0 };
    ProgressReporter snap_progress(global, "snap", polys.size());

#pragma omp parallel
    {
        try {
            GeosContext tctx;
            algo::LineSnapper snapper(tctx, index);
            algo::SnapStats local;
#ifdef _OPENMP
            const bool reporter_thread = omp_get_thread_num() == 0;
#else
            const bool reporter_thread = true;
#endif

#pragma omp for schedule(dynamic, 4)
            for (int i = 0; i < n; ++i) {
                FeatureResult& r = results[static_cast<size_t>(i)];
                try {
                    const GEOSGeometry* src = polys.geometry(static_cast<size_t>(i));
                    GEOSGeometry* g = snapper.snap(src, local);
                    if (g && GEOSisValid_r(tctx, g) != 1) {
                        r.invalid = true;
                        if (policy == InvalidPolicy::Revert) {
                            GEOSGeom_destroy_r(tctx, g);
                            g = nullptr;
                            r.reverted = true;
                        }
                        else if (policy == InvalidPolicy::Fix) {
                            GEOSGeometry* fixed = GEOSMakeValid_r(tctx, g);
                            if (fixed) {
                                GEOSGeom_destroy_r(tctx, g);
                                g = fixed;
                                r.fixed = true;
                            }
                        }
                    }
                    r.geom = g;
                }
                catch (const std::exception& e) {
                    r.error = e.what();
                }
                const size_t d = ++done;
                if (reporter_thread) snap_progress.update(d);
            }

#pragma omp critical(geometron_snap_stats)
            stats.add(local);
        }
        catch (const std::exception& e) {
#pragma omp critical(geometron_snap_fatal)
            fatal = e.what();
        }
    }
    snap_progress.update(done.load());
    snap_progress.finish();
    if (!fatal.empty()) {
        for (auto& r : results) if (r.geom) GEOSGeom_destroy_r(ctx, r.geom);
        throw std::runtime_error(fatal);
    }

    // 4. Raccolta risultati (le geometrie create nei thread passano al layer)
    size_t changed = 0, invalid = 0, reverted = 0, fixed = 0, errors = 0;
    for (size_t i = 0; i < results.size(); ++i) {
        FeatureResult& r = results[i];
        if (!r.error.empty()) {
            ++errors;
            if (!global.quiet) std::fprintf(stderr, "errore feature %zu: %s (geometria lasciata invariata)\n", i + 1, r.error.c_str());
        }
        if (r.invalid) {
            ++invalid;
            if (global.verbose && invalid <= 20) std::fprintf(stderr, "feature %zu: geometria non valida dopo lo snap%s\n", i + 1,
                                             r.reverted ? " (ripristinata)" : r.fixed ? " (corretta con MakeValid)" : "");
        }
        if (global.verbose && r.invalid && invalid == 21)
            std::fprintf(stderr, "... (elenco troncato: usa 'geometron info --check-valid -v' sull'output)\n");
        if (r.reverted) ++reverted;
        if (r.fixed) ++fixed;
        if (r.geom) {
            polys.set_geometry(i, r.geom);
            r.geom = nullptr;
            ++changed;
        }
    }

    // 5. Salvataggio (attributi, .prj e .cpg dei poligoni preservati)
    {
        ProgressReporter pr(global, "scrittura", polys.size());
        io::save_shapefile(ctx, out_path, polys, pr.callback());
    }

    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    GEOMETRON_LOG(global, "poligoni modificati: %zu su %zu\n", changed, polys.size());
    GEOMETRON_LOG(global, "anelli modificati: %zu, tratti sostituiti: %zu, tratti scartati: %zu, vertici inseriti: %zu\n",
                  stats.rings_changed, stats.stretches_replaced, stats.stretches_rejected, stats.vertices_inserted);
    if (invalid)
        GEOMETRON_LOG(global, "geometrie non valide dopo lo snap: %zu (ripristinate: %zu, corrette: %zu)\n", invalid, reverted, fixed);
    if (errors) GEOMETRON_LOG(global, "feature con errori: %zu\n", errors);
    GEOMETRON_LOG(global, "output: %s (%d thread, %.2f s)\n", out_path.c_str(), nthreads, secs);
    return errors ? 2 : 0;
}

} // namespace geometron
