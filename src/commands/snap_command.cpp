#include "snap_command.h"
#include "common.h"

#include "../algo/line_snapper.h"
#include "../core/geos_context.h"
#include "../io/datasource.h"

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

std::string SnapCommand::description() const {
    return "Per ogni poligono, i tratti di bordo che distano meno della tolleranza da una linea\n"
           "vengono sostituiti dalla sequenza di vertici della linea: dopo l'operazione il bordo\n"
           "coincide esattamente con la linea e i suoi vertici sono quelli della linea.\n"
           "Gli attributi dei poligoni sono preservati. Elaborazione parallela (OpenMP).";
}

std::vector<ParamSpec> SnapCommand::params() const {
    std::vector<ParamSpec> p;
    {
        ParamSpec s; s.name = "lines"; s.short_name = 'l'; s.kind = ParamKind::InputLayer; s.geom = GeomHint::Line;
        s.label = "Linee di riferimento"; s.help = "layer lineare di riferimento"; s.required = true;
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "polygons"; s.short_name = 'p'; s.kind = ParamKind::InputLayer; s.geom = GeomHint::Polygon;
        s.label = "Poligoni da modificare"; s.help = "layer poligonale da modificare"; s.required = true;
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "tolerance"; s.short_name = 't'; s.kind = ParamKind::Real; s.value_name = "DIST";
        s.label = "Tolleranza"; s.help = "distanza massima di ricerca, nelle unita' del layer"; s.required = true;
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "on-invalid"; s.kind = ParamKind::Choice; s.choices = { "keep", "revert", "fix" };
        s.default_value = "keep"; s.label = "Geometrie non valide";
        s.help = "geometria non valida dopo lo snap: keep = mantieni, revert = originale, fix = GEOSMakeValid";
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "output"; s.short_name = 'o'; s.kind = ParamKind::OutputLayer; s.geom = GeomHint::Polygon;
        s.label = "Poligoni in uscita"; s.help = "layer di output (attributi dei poligoni preservati)"; s.required = true;
        p.push_back(s);
    }
    return p;
}

int SnapCommand::execute(const ParamValues& v, RunContext& rc) {
    const std::string lines_path = v.get("lines");
    const std::string polys_path = v.get("polygons");
    const std::string out_path = v.get("output");
    const double tol = v.get_real("tolerance");
    const InvalidPolicy policy = parse_policy(v.get("on-invalid"));
    if (!(tol > 0)) throw std::invalid_argument("la tolleranza deve essere > 0");
    const GlobalOptions& global = rc.options;

    // Controllo anticipato: evita di elaborare tutto per poi fallire in scrittura.
    if (!global.overwrite && io::layer_exists(out_path))
        throw std::runtime_error("il layer di output esiste gia': " + out_path + " (abilitare la sovrascrittura, -y)");

    const auto t0 = std::chrono::steady_clock::now();
    GeosContext ctx;

    // 1. Caricamento
    io::Layer lines_layer(ctx);
    {
        Phase ph(rc, "lettura linee", 0);
        lines_layer = io::load_layer(ctx, lines_path, ph.callback());
    }
    report_layer_warnings(rc, lines_path, lines_layer);
    if (io::shape_family(lines_layer.shape_type) != io::ShapeFamily::PolyLine)
        throw std::runtime_error(lines_path + ": atteso un layer lineare, trovato " + io::shape_type_name(lines_layer.shape_type));

    io::Layer polys(ctx);
    {
        Phase ph(rc, "lettura poligoni", 0);
        polys = io::load_layer(ctx, polys_path, ph.callback());
    }
    report_layer_warnings(rc, polys_path, polys);
    if (io::shape_family(polys.shape_type) != io::ShapeFamily::Polygon)
        throw std::runtime_error(polys_path + ": atteso un layer poligonale, trovato " + io::shape_type_name(polys.shape_type));
    rc.check_cancelled();

    // 2. Indice spaziale delle linee (unico, in sola lettura, condiviso dai thread)
    const auto t_idx = std::chrono::steady_clock::now();
    algo::LineIndex index(algo::extract_lines(ctx, lines_layer), tol);
    size_t line_vertices = 0;
    for (const auto& l : index.lines()) line_vertices += l.pts.size();
    rc.detail(strprintf("[indice linee] %zu linee, %zu vertici, %.2f s", index.lines().size(), line_vertices,
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - t_idx).count()));
    rc.info(strprintf("linee: %zu (da %zu feature), poligoni: %zu, tolleranza: %g",
                      index.lines().size(), lines_layer.size(), polys.size(), tol));

    // 3. Elaborazione parallela: ogni thread ha il proprio contesto GEOS.
    const int nthreads = configure_threads(global);
    const int n = static_cast<int>(polys.size());
    std::vector<FeatureResult> results(polys.size());
    algo::SnapStats stats;
    std::string fatal;
    std::atomic<size_t> done{ 0 };
    Phase snap_progress(rc, "snap", polys.size());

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
                if (rc.cancelled()) continue;       // non si puo' uscire da un omp for: si saltano le iterazioni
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
    if (!fatal.empty() || rc.cancelled()) {
        for (auto& r : results) if (r.geom) GEOSGeom_destroy_r(ctx, r.geom);
        rc.check_cancelled();
        throw std::runtime_error(fatal);
    }

    // 4. Raccolta risultati (le geometrie create nei thread passano al layer)
    size_t changed = 0, invalid = 0, reverted = 0, fixed = 0, errors = 0;
    for (size_t i = 0; i < results.size(); ++i) {
        FeatureResult& r = results[i];
        if (!r.error.empty()) {
            ++errors;
            rc.warning(strprintf("errore feature %zu: %s (geometria lasciata invariata)", i + 1, r.error.c_str()));
        }
        if (r.invalid) {
            ++invalid;
            if (invalid <= 20)
                rc.detail(strprintf("feature %zu: geometria non valida dopo lo snap%s", i + 1,
                                    r.reverted ? " (ripristinata)" : r.fixed ? " (corretta con MakeValid)" : ""));
            else if (invalid == 21)
                rc.detail("... (elenco troncato: usa il comando info con --check-valid sull'output)");
        }
        if (r.reverted) ++reverted;
        if (r.fixed) ++fixed;
        if (r.geom) {
            polys.set_geometry(i, r.geom);
            r.geom = nullptr;
            ++changed;
        }
    }

    // 5. Salvataggio (attributi, sistema di riferimento e codifica dei poligoni preservati)
    {
        Phase ph(rc, "scrittura", polys.size());
        io::save_layer(ctx, out_path, polys, global.overwrite, ph.callback());
    }

    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    rc.info(strprintf("poligoni modificati: %zu su %zu", changed, polys.size()));
    rc.info(strprintf("anelli modificati: %zu, tratti sostituiti: %zu, tratti scartati: %zu, vertici inseriti: %zu",
                      stats.rings_changed, stats.stretches_replaced, stats.stretches_rejected, stats.vertices_inserted));
    if (invalid)
        rc.info(strprintf("geometrie non valide dopo lo snap: %zu (ripristinate: %zu, corrette: %zu)", invalid, reverted, fixed));
    if (errors) rc.info(strprintf("feature con errori: %zu", errors));
    rc.info(strprintf("output: %s (%d thread, %.2f s)", out_path.c_str(), nthreads, secs));
    return errors ? 2 : 0;
}

} // namespace geometron
