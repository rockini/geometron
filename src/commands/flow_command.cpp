#include "flow_command.h"
#include "common.h"

#include "../algo/river_flow.h"
#include "../core/geos_context.h"
#include "../io/datasource.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>

namespace geometron {

std::string FlowCommand::description() const {
    return "Ogni tratto di fiume riceve l'area della propria cella di Voronoi (approssimata\n"
           "campionando le linee), ritagliata sull'area di studio: e' il bacino sotteso con\n"
           "terreno piatto. Poi il flusso viene propagato secondo il verso delle linee\n"
           "(dal primo all'ultimo vertice); alle biforcazioni si divide in parti uguali.\n"
           "L'uscita e' il layer dei fiumi con i campi dell'area locale e del flusso.";
}

std::vector<ParamSpec> FlowCommand::params() const {
    std::vector<ParamSpec> p;
    {
        ParamSpec s; s.name = "area"; s.short_name = 'a'; s.kind = ParamKind::InputLayer; s.geom = GeomHint::Polygon;
        s.label = "Area di studio"; s.help = "layer poligonale dell'area (es. la regione); piu' poligoni vengono uniti";
        s.required = true; p.push_back(s);
    }
    {
        ParamSpec s; s.name = "rivers"; s.short_name = 'r'; s.kind = ParamKind::InputLayer; s.geom = GeomHint::Line;
        s.label = "Grafo dei fiumi"; s.help = "layer lineare; il verso di ogni linea (dal primo all'ultimo vertice) e' il senso di scorrimento";
        s.required = true; p.push_back(s);
    }
    {
        ParamSpec s; s.name = "field"; s.short_name = 'f'; s.kind = ParamKind::Text; s.default_value = "FLUSSO";
        s.label = "Campo flusso"; s.help = "nome del campo numerico per il flusso accumulato (max 10 caratteri per gli shapefile)";
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "area-field"; s.kind = ParamKind::Text; s.default_value = "AREA_LOC";
        s.label = "Campo area locale"; s.help = "nome del campo per l'area del bacino locale (vuoto = non scriverlo)";
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "step"; s.short_name = 's'; s.kind = ParamKind::Real; s.value_name = "DIST"; s.default_value = "0";
        s.label = "Passo di campionamento"; s.help = "distanza tra i punti usati per approssimare il Voronoi delle linee (0 = automatico, circa 200000 punti)";
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "node-tolerance"; s.kind = ParamKind::Real; s.value_name = "DIST"; s.default_value = "0";
        s.label = "Tolleranza nodi"; s.help = "estremi di linee piu' vicini di questa distanza sono lo stesso nodo (0 = solo coincidenti)";
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "output"; s.short_name = 'o'; s.kind = ParamKind::OutputLayer; s.geom = GeomHint::Line;
        s.label = "Fiumi in uscita"; s.help = "layer dei fiumi con i campi di area locale e flusso"; s.required = true;
        p.push_back(s);
    }
    {
        ParamSpec s; s.name = "cells"; s.short_name = 'c'; s.kind = ParamKind::OutputLayer; s.geom = GeomHint::Polygon;
        s.label = "Bacini in uscita (facoltativo)"; s.help = "layer poligonale con il bacino locale di ogni linea, per controllo";
        p.push_back(s);
    }
    return p;
}

int FlowCommand::execute(const ParamValues& v, RunContext& rc) {
    const std::string area_path = v.get("area");
    const std::string rivers_path = v.get("rivers");
    const std::string out_path = v.get("output");
    const std::string cells_path = v.get("cells");
    const std::string flow_field = v.get("field", "FLUSSO");
    const std::string area_field = v.get("area-field");
    const double step = v.get_real("step");
    const double node_tol = v.get_real("node-tolerance");
    if (step < 0 || node_tol < 0) throw std::invalid_argument("passo e tolleranza dei nodi non possono essere negativi");
    if (flow_field.empty()) throw std::invalid_argument("il nome del campo flusso e' vuoto");
    if (flow_field == area_field) throw std::invalid_argument("i campi di flusso e area locale devono avere nomi diversi");
    const GlobalOptions& global = rc.options;
    for (const std::string* p : { &out_path, &cells_path })
        if (!p->empty() && !global.overwrite && io::layer_exists(*p))
            throw std::runtime_error("il layer di output esiste gia': " + *p + " (abilitare la sovrascrittura, -y)");

    const auto t0 = std::chrono::steady_clock::now();
    GeosContext ctx;
    configure_threads(global);

    // 1. Caricamento
    io::Layer area_layer(ctx);
    {
        Phase ph(rc, "lettura area", 0);
        area_layer = io::load_layer(ctx, area_path, ph.callback());
    }
    report_layer_warnings(rc, area_path, area_layer);
    if (io::shape_family(area_layer.shape_type) != io::ShapeFamily::Polygon)
        throw std::runtime_error(area_path + ": atteso un layer poligonale, trovato " + io::shape_type_name(area_layer.shape_type));

    io::Layer rivers(ctx);
    {
        Phase ph(rc, "lettura fiumi", 0);
        rivers = io::load_layer(ctx, rivers_path, ph.callback());
    }
    report_layer_warnings(rc, rivers_path, rivers);
    if (io::shape_family(rivers.shape_type) != io::ShapeFamily::PolyLine)
        throw std::runtime_error(rivers_path + ": atteso un layer lineare, trovato " + io::shape_type_name(rivers.shape_type));
    rc.check_cancelled();

    // 2. Area di studio = unione dei poligoni (resa valida se serve)
    GeomPtr region;
    {
        std::vector<GEOSGeometry*> parts;
        for (size_t i = 0; i < area_layer.size(); ++i)
            if (area_layer.geometry(i)) parts.push_back(GEOSGeom_clone_r(ctx, area_layer.geometry(i)));
        if (parts.empty()) throw std::runtime_error(area_path + ": nessun poligono");
        GeomPtr coll = make_geom(ctx, GEOSGeom_createCollection_r(ctx, GEOS_GEOMETRYCOLLECTION, parts.data(),
                                                                  static_cast<unsigned int>(parts.size())));
        if (GEOSisValid_r(ctx, coll.get()) != 1 || parts.size() > 1) {
            GeomPtr valid = make_geom(ctx, GEOSMakeValid_r(ctx, coll.get()));
            if (!valid) throw std::runtime_error("area di studio non valida");
            region = make_geom(ctx, GEOSUnaryUnion_r(ctx, valid.get()));
        }
        else {
            region = make_geom(ctx, GEOSGeom_clone_r(ctx, area_layer.geometry(0)));
        }
        if (!region) throw std::runtime_error("unione dell'area di studio fallita");
    }

    // 3. Linee (una parte di multilinea = un arco del grafo)
    std::vector<algo::SnapLine> lines = algo::extract_lines(ctx, rivers);
    if (lines.empty()) throw std::runtime_error(rivers_path + ": nessuna linea valida");
    size_t multipart = 0;
    for (size_t i = 1; i < lines.size(); ++i) if (lines[i].feature == lines[i - 1].feature) ++multipart;
    if (multipart)
        rc.warning(strprintf("%zu parti di multilinee trattate come archi separati (la feature riceve la somma delle aree "
                             "e il flusso massimo delle sue parti)", multipart));

    // 4. Bacini locali
    algo::CatchmentOptions opt;
    opt.step = step;
    opt.want_cells = !cells_path.empty();
    std::unique_ptr<Phase> ph;
    std::string ph_name;
    auto progress = [&](const char* phase, size_t done, size_t total) {
        if (ph_name != phase) {
            if (ph) ph->finish();
            ph_name = phase;
            ph = std::make_unique<Phase>(rc, phase, total);
        }
        ph->update(done);
    };
    algo::CatchmentResult cr = algo::compute_catchments(ctx, lines, region.get(), opt, progress, [&]() { return rc.cancelled(); });
    if (ph) ph->finish();
    ph.reset();
    rc.detail(strprintf("[voronoi] passo %g, %zu punti di campionamento", cr.step, cr.points));
    // Le celle vanno liberate anche in caso di errore
    struct CellsGuard {
        GEOSContextHandle_t c; std::vector<GEOSGeometry*>& v;
        ~CellsGuard() { for (auto* g : v) if (g) GEOSGeom_destroy_r(c, g); }
    } guard{ ctx, cr.cells };

    // 5. Flusso
    algo::FlowResult fr = algo::accumulate_flow(lines, cr.area, node_tol);
    rc.info(strprintf("archi: %zu, nodi: %zu, sorgenti: %zu, foci: %zu, confluenze: %zu, biforcazioni: %zu",
                      lines.size(), fr.nodes, fr.sources, fr.outlets, fr.confluences, fr.bifurcations));
    if (fr.cyclic_edges)
        rc.warning(strprintf("%zu archi fanno parte di cicli: il loro flusso e' approssimato (controllare il verso delle linee)",
                             fr.cyclic_edges));
    const double coverage = cr.region_area > 0 ? 100.0 * cr.assigned_area / cr.region_area : 0.0;
    rc.info(strprintf("area di studio: %.6g, assegnata ai fiumi: %.6g (%.2f%%)", cr.region_area, cr.assigned_area, coverage));

    // 6. Valori per feature
    const size_t nf = rivers.size();
    std::vector<double> f_area(nf, 0.0), f_flow(nf, 0.0);
    std::vector<char> has(nf, 0);
    for (size_t e = 0; e < lines.size(); ++e) {
        const size_t f = lines[e].feature;
        f_area[f] += cr.area[e];
        f_flow[f] = has[f] ? std::max(f_flow[f], fr.flow[e]) : fr.flow[e];
        has[f] = 1;
    }
    double max_flow = 0;
    for (double x : f_flow) max_flow = std::max(max_flow, x);
    rc.info(strprintf("flusso massimo: %.6g", max_flow));

    auto field_for = [&](const std::string& name) -> size_t {
        const int idx = rivers.attributes.field_index(name);
        if (idx >= 0) {
            const io::FieldType t = rivers.attributes.fields()[static_cast<size_t>(idx)].type;
            if (t != io::FieldType::Real && t != io::FieldType::Integer)
                throw std::runtime_error("il campo " + name + " esiste gia' e non e' numerico");
            rc.warning("il campo " + name + " esiste gia': i valori vengono sostituiti");
            return static_cast<size_t>(idx);
        }
        io::FieldDef fd;
        fd.name = name;
        fd.type = io::FieldType::Real;
        fd.width = 24;
        fd.precision = 6;
        return rivers.attributes.add_field(fd);
    };
    const size_t fi_flow = field_for(flow_field);
    const size_t fi_area = area_field.empty() ? SIZE_MAX : field_for(area_field);
    for (size_t f = 0; f < nf; ++f) {
        rivers.attributes.set(f, fi_flow, has[f] ? io::Value::real(f_flow[f]) : io::Value::null());
        if (fi_area != SIZE_MAX) rivers.attributes.set(f, fi_area, has[f] ? io::Value::real(f_area[f]) : io::Value::null());
    }
    rc.check_cancelled();

    // 7. Salvataggio
    {
        Phase p(rc, "scrittura fiumi", nf);
        io::save_layer(ctx, out_path, rivers, global.overwrite, p.callback());
    }
    if (!cells_path.empty()) {
        io::Layer cells(ctx);
        cells.shape_type = io::ShapeType::Polygon;
        cells.crs_wkt = rivers.crs_wkt;
        cells.grid = rivers.grid;
        io::FieldDef fid; fid.name = "FIUME"; fid.type = io::FieldType::Integer; fid.width = 10;
        io::FieldDef fa; fa.name = "AREA"; fa.type = io::FieldType::Real; fa.width = 24; fa.precision = 6;
        cells.attributes.add_field(fid);
        cells.attributes.add_field(fa);
        for (size_t e = 0; e < lines.size(); ++e) {
            if (!cr.cells[e]) continue;
            const size_t r = cells.add_feature(cr.cells[e]);
            cr.cells[e] = nullptr;      // ora e' del layer
            cells.attributes.set(r, 0, io::Value::integer(static_cast<int64_t>(lines[e].feature) + 1));
            cells.attributes.set(r, 1, io::Value::real(cr.area[e]));
        }
        Phase p(rc, "scrittura bacini", cells.size());
        io::save_layer(ctx, cells_path, cells, global.overwrite, p.callback());
        rc.info("bacini: " + cells_path);
    }

    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    rc.info(strprintf("output: %s (%.2f s)", out_path.c_str(), secs));
    return 0;
}

} // namespace geometron
