#pragma once

// Utilita' condivise dai comandi.

#include "../core/command.h"
#include "../io/shapefile_layer.h"

#include <cstdio>
#include <string>

namespace geometron {

// Stampa su stderr gli avvisi di caricamento di un layer (se non in modalita' quiet).
void print_layer_warnings(const std::string& label, const io::Layer& layer, const GlobalOptions& g);

// Numero di thread effettivo (0 = default OpenMP). Applica omp_set_num_threads se richiesto.
int configure_threads(const GlobalOptions& g);

// printf condizionato da quiet.
#define GEOMETRON_LOG(g, ...) do { if (!(g).quiet) std::fprintf(stdout, __VA_ARGS__); } while (0)

} // namespace geometron
