#pragma once

// Flusso su un grafo idrografico con bacini approssimati da un diagramma di Voronoi.
//
// 1. Bacino locale di ogni tratto di fiume ("terreno piatto"): e' l'insieme dei punti
//    dell'area di studio piu' vicini a quel tratto che a qualunque altro, cioe' la sua
//    cella nel diagramma di Voronoi dei segmenti. Viene approssimato campionando ogni
//    linea con punti a passo costante (sempre interni alla linea: le giunzioni non si
//    duplicano), calcolando il Voronoi dei punti (GEOSVoronoiDiagram_r), ritagliando le
//    celle sull'area e sommando le aree delle celle che appartengono alla stessa linea.
//    Piu' il passo e' piccolo rispetto alla distanza tra i fiumi, migliore e' l'approssimazione.
//
// 2. Accumulo: ogni linea e' un arco orientato dal primo all'ultimo vertice (senso di
//    scorrimento). I nodi sono gli estremi delle linee (coincidenti, o entro la tolleranza
//    dei nodi). In ordine topologico:
//        flusso(arco) = area_locale(arco) + afflusso(nodo iniziale) / archi_uscenti(nodo iniziale)
//    dove afflusso(nodo) = somma dei flussi degli archi che vi arrivano: a una biforcazione
//    il flusso si divide in parti uguali. Eventuali cicli vengono segnalati e chiusi con
//    l'afflusso parziale disponibile.

#include "line_snapper.h"

#include <geos_c.h>

#include <cstddef>
#include <functional>
#include <vector>

namespace geometron::algo {

struct CatchmentOptions {
    double step = 0;                    // passo di campionamento (0 = automatico)
    size_t auto_target_points = 200000; // punti totali desiderati con il passo automatico
    bool want_cells = false;            // restituisce anche il bacino di ogni linea come poligono
};

struct CatchmentResult {
    std::vector<double> area;           // area del bacino locale di ogni linea
    std::vector<GEOSGeometry*> cells;   // (se richieste) bacino di ogni linea, nullptr se vuoto; contesto del chiamante
    double step = 0;                    // passo effettivamente usato
    size_t points = 0;                  // punti di campionamento
    double region_area = 0;
    double assigned_area = 0;           // somma delle aree (= region_area se tutta l'area e' coperta)
};

// Callback di avanzamento della fase di ritaglio (chiamata dal thread 0).
using StepProgress = std::function<void(const char* phase, size_t done, size_t total)>;

// region: area di studio (poligono o multipoligono). Le linee sono quelle di extract_lines.
// Usa OpenMP (un contesto GEOS per thread). cancelled() viene interrogata periodicamente.
// Lancia std::runtime_error.
CatchmentResult compute_catchments(GEOSContextHandle_t ctx, const std::vector<SnapLine>& lines, const GEOSGeometry* region,
                                   const CatchmentOptions& opt, const StepProgress& progress = StepProgress(),
                                   const std::function<bool()>& cancelled = std::function<bool()>());

struct FlowResult {
    std::vector<double> flow;           // flusso di ogni linea
    size_t nodes = 0, sources = 0, outlets = 0, bifurcations = 0, confluences = 0;
    size_t cyclic_edges = 0;            // archi in cicli (flusso approssimato)
};

// node_tolerance = 0: i nodi coincidono solo se gli estremi sono identici.
FlowResult accumulate_flow(const std::vector<SnapLine>& lines, const std::vector<double>& local_area, double node_tolerance);

} // namespace geometron::algo
