#pragma once

// Utilita' condivise dai comandi.

#include "../core/command.h"
#include "../io/shapefile_layer.h"

#include <chrono>
#include <exception>
#include <cstdio>
#include <mutex>
#include <string>

namespace geometron {

// Riporta gli avvisi di caricamento di un layer (max 10, tutti in modalita' verbose).
void report_layer_warnings(RunContext& rc, const std::string& label, const io::Layer& layer);

// Numero di thread effettivo (0 = default OpenMP). Applica omp_set_num_threads se richiesto.
int configure_threads(const GlobalOptions& g);

// Formatta come printf.
std::string strprintf(const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// Avanzamento di una fase: limita la frequenza delle chiamate a RunContext::progress
// (al massimo ~10 al secondo) e controlla l'annullamento.
// update() non e' thread-safe: con OpenMP va chiamato da un solo thread.
class Phase {
public:
    Phase(RunContext& rc, std::string label, size_t total);
    ~Phase() { if (std::uncaught_exceptions() == 0) finish(); }
    Phase(const Phase&) = delete;
    Phase& operator=(const Phase&) = delete;

    void update(size_t done);
    void finish();
    void set_total(size_t t) { total_ = t; }

    // Adattatore per io::ProgressFn (lancia "operazione annullata" se richiesto).
    io::ProgressFn callback() {
        return [this](size_t d, size_t t) { total_ = t; rc_.check_cancelled(); update(d); };
    }

private:
    RunContext& rc_;
    std::string label_;
    size_t total_;
    size_t last_done_ = 0;
    bool finished_ = false;
    std::chrono::steady_clock::time_point last_;
};

// RunContext per la console: messaggi su stdout, avvisi e avanzamento su stderr.
// L'avanzamento e' stampato solo con --verbose (ogni secondo su console, ogni 10 s su file).
class ConsoleRunContext : public RunContext {
public:
    explicit ConsoleRunContext(const GlobalOptions& g);
    void info(const std::string& msg) override;
    void warning(const std::string& msg) override;
    void detail(const std::string& msg) override;
    void progress(const std::string& phase, size_t done, size_t total, bool final_update) override;

private:
    std::mutex mu_;
    bool tty_;
    std::string phase_;
    std::chrono::steady_clock::time_point phase_start_, last_print_;
    bool line_open_ = false;
};

} // namespace geometron
