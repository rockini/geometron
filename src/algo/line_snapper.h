#pragma once

// Snap del bordo di poligoni su linee di riferimento.
//
// Problema: una linea e' "quasi" coincidente con una parte del bordo di un poligono.
// Entro una tolleranza massima, il tratto di bordo corrispondente viene SOSTITUITO
// dalla sequenza di vertici della linea: dopo lo snap i vertici del poligono lungo
// quel tratto sono esattamente (bit a bit) quelli della linea. Non si tratta quindi
// di spostare ogni vertice sul vertice piu' vicino: il numero di vertici del tratto
// puo' cambiare.
//
// Algoritmo per ogni anello (esterno o buco) e ogni linea candidata:
//  0. si considerano solo i pezzi di linea vicini all'anello (indice LineIndex);
//  1. si marcano i vertici della linea entro tolleranza dall'anello e si verifica
//     che anche i segmenti tra essi restino entro tolleranza (campionamento);
//  2. ogni sequenza massimale di vertici/segmenti "vicini" (run) e' un tratto da applicare;
//     dalle estremita' del run si tolgono i vertici che "sforano" oltre un angolo
//     dell'anello (si proiettano tutti sullo stesso punto del bordo);
//  3. si proiettano gli estremi del run sull'anello: individuano due archi possibili;
//     si sceglie l'arco i cui vertici sono tutti entro tolleranza dal run e la cui
//     lunghezza e' piu' simile a quella del run;
//  4. i vertici dell'arco vengono rimossi e sostituiti dai vertici del run, nel verso
//     coerente con quello dell'anello; i vertici dell'anello adiacenti agli estremi e
//     entro tolleranza da essi vengono assorbiti (niente "dentini" agli estremi);
//  5. i vertici inseriti sono "bloccati": un run successivo (altra linea) non puo'
//     rimuoverli, se non per sostituirli con un vertice identico (linee che si toccano).
//  Caso speciale: linea chiusa che corrisponde a tutto l'anello -> l'anello diventa la linea.
//
// Le distanze punto-anello sono calcolate con un indice di segmenti (BoxTree) costruito
// per ogni anello: costo O(log n) per query, senza allocare geometrie GEOS.
// Le operazioni GEOS (lettura coordinate, costruzione del risultato) usano l'API C
// rientrante con il contesto passato al costruttore: con OpenMP creare un LineSnapper
// per thread; il LineIndex invece e' unico e condiviso.

#include "../io/shapefile_layer.h"
#include "box_tree.h"

#include <geos_c.h>

#include <cstddef>
#include <vector>

namespace geometron::algo {

struct Coord {
    double x = 0, y = 0, z = 0;
};

struct SnapLine {
    std::vector<Coord> pts;
    double minx = 0, miny = 0, maxx = 0, maxy = 0;
    size_t feature = 0;         // indice della feature di origine nel layer lineare
};

struct SnapStats {
    size_t rings_changed = 0;
    size_t stretches_replaced = 0;      // tratti di bordo sostituiti
    size_t stretches_rejected = 0;      // tratti vicini ma non applicabili in modo univoco
    size_t vertices_inserted = 0;

    void add(const SnapStats& o) {
        rings_changed += o.rings_changed;
        stretches_replaced += o.stretches_replaced;
        stretches_rejected += o.stretches_rejected;
        vertices_inserted += o.vertices_inserted;
    }
};

// Indice spaziale delle linee, condiviso (sola lettura) da tutti i thread.
// Le linee sono divise in "pezzi" di al piu' kChunkSegments segmenti: una linea lunga
// che attraversa tutto il dataset viene cosi' esaminata solo nei pezzi vicini al poligono.
class LineIndex {
public:
    static constexpr size_t kChunkSegments = 32;

    LineIndex(std::vector<SnapLine> lines, double tolerance);

    const std::vector<SnapLine>& lines() const { return lines_; }
    double tolerance() const { return tol_; }

    struct Hit {
        size_t line;
        size_t first, last;     // intervallo di vertici [first, last] della linea
    };
    // Pezzi di linea il cui envelope (allargato della tolleranza) interseca il rettangolo.
    // Ordinati per linea e vertice; pezzi contigui della stessa linea vengono uniti.
    std::vector<Hit> query(const Box& box) const;

private:
    struct Chunk { size_t line, first, last; };
    std::vector<SnapLine> lines_;
    std::vector<Chunk> chunks_;
    BoxTree tree_;
    double tol_;
};

// Estrae le linee (LineString e componenti di MultiLineString) da un layer.
// Da chiamare nel thread principale; il risultato e' sola lettura e condivisibile tra thread.
std::vector<SnapLine> extract_lines(GEOSContextHandle_t ctx, const io::Layer& layer);

class LineSnapper {
public:
    LineSnapper(GEOSContextHandle_t ctx, const LineIndex& index);

    // Applica lo snap a una geometria poligonale (Polygon/MultiPolygon).
    // Ritorna una NUOVA geometria (creata nel contesto di questo snapper) se il
    // bordo e' stato modificato, nullptr se non ci sono modifiche.
    GEOSGeometry* snap(const GEOSGeometry* polygonal, SnapStats& stats);

    // Snap di un singolo anello chiuso (primo punto == ultimo).
    bool snap_ring(std::vector<Coord>& closed_ring, SnapStats& stats);

private:
    GEOSContextHandle_t ctx_;
    const LineIndex& index_;
    double tol_;
};

} // namespace geometron::algo
