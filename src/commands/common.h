#pragma once

// Utilita' condivise dai comandi.

#include "../core/command.h"
#include "../io/shapefile_layer.h"

#include <chrono>
#include <cstdio>
#include <string>

namespace geometron {

// Stampa su stderr gli avvisi di caricamento di un layer (se non in modalita' quiet).
void print_layer_warnings(const std::string& label, const io::Layer& layer, const GlobalOptions& g);

// Numero di thread effettivo (0 = default OpenMP). Applica omp_set_num_threads se richiesto.
int configure_threads(const GlobalOptions& g);

// Avanzamento di una fase, stampato su stderr solo con --verbose.
// Aggiorna al massimo una volta al secondo; su console riscrive la stessa riga.
// update() non e' thread-safe: con OpenMP va chiamato da un solo thread.
class ProgressReporter {
public:
    ProgressReporter(const GlobalOptions& g, const std::string& label, size_t total);
    ~ProgressReporter() { finish(); }
    void update(size_t done);
    void finish();                          // stampa la riga finale con il tempo impiegato
    double elapsed() const;

    // Adattatore per io::ProgressFn
    io::ProgressFn callback() { return [this](size_t d, size_t t) { total_ = t; update(d); }; }

private:
    void print(size_t done, bool final_line);
    bool enabled_;
    bool tty_;
    bool finished_ = false;
    std::string label_;
    size_t total_;
    size_t last_done_ = 0;
    std::chrono::steady_clock::time_point start_, last_print_;
};

// Messaggio di fase su stderr (solo con --verbose).
void verbose_log(const GlobalOptions& g, const char* fmt, ...);

// printf condizionato da quiet.
#define GEOMETRON_LOG(g, ...) do { if (!(g).quiet) std::fprintf(stdout, __VA_ARGS__); } while (0)

} // namespace geometron
