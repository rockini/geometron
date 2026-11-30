#include "common.h"

#include <cstdarg>

#ifdef _OPENMP
#include <omp.h>
#endif

#ifdef _WIN32
#include <io.h>
#define GEOMETRON_ISATTY(f) _isatty(_fileno(f))
#else
#include <unistd.h>
#define GEOMETRON_ISATTY(f) isatty(fileno(f))
#endif

namespace geometron {

void print_layer_warnings(const std::string& label, const io::Layer& layer, const GlobalOptions& g) {
    if (g.quiet || layer.warnings.empty()) return;
    const size_t max_shown = g.verbose ? layer.warnings.size() : 10;
    for (size_t i = 0; i < layer.warnings.size() && i < max_shown; ++i)
        std::fprintf(stderr, "avviso [%s]: %s\n", label.c_str(), layer.warnings[i].c_str());
    if (layer.warnings.size() > max_shown)
        std::fprintf(stderr, "avviso [%s]: ... altri %zu avvisi (usa --verbose per vederli tutti)\n",
                     label.c_str(), layer.warnings.size() - max_shown);
}

int configure_threads(const GlobalOptions& g) {
#ifdef _OPENMP
    if (g.threads > 0) omp_set_num_threads(g.threads);
    return omp_get_max_threads();
#else
    (void)g;
    return 1;
#endif
}

ProgressReporter::ProgressReporter(const GlobalOptions& g, const std::string& label, size_t total)
    : enabled_(g.verbose && !g.quiet), tty_(GEOMETRON_ISATTY(stderr) != 0), label_(label), total_(total) {
    start_ = last_print_ = std::chrono::steady_clock::now();
}

double ProgressReporter::elapsed() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
}

void ProgressReporter::update(size_t done) {
    last_done_ = done;
    if (!enabled_ || finished_) return;
    const auto now = std::chrono::steady_clock::now();
    // Su console ogni secondo; su file/pipe ogni 10 secondi per non riempire il log.
    const double every = tty_ ? 1.0 : 10.0;
    if (std::chrono::duration<double>(now - last_print_).count() < every) return;
    last_print_ = now;
    print(done, false);
}

void ProgressReporter::finish() {
    if (!enabled_ || finished_) return;
    finished_ = true;
    print(last_done_ > 0 ? last_done_ : total_, true);
}

void ProgressReporter::print(size_t done, bool final_line) {
    const double t = elapsed();
    const double pct = total_ ? 100.0 * double(done) / double(total_) : 100.0;
    char eta[64] = "";
    if (!final_line && done > 0 && done < total_) {
        const double rem = t * double(total_ - done) / double(done);
        std::snprintf(eta, sizeof eta, ", circa %.0f s rimanenti", rem);
    }
    std::fprintf(stderr, "%s[%s] %zu/%zu (%.1f%%) %.1f s%s%s",
                 tty_ ? "\r" : "", label_.c_str(), done, total_, pct, t, eta,
                 final_line ? (tty_ ? "          \n" : "\n") : (tty_ ? "    " : "\n"));
    std::fflush(stderr);
}

void verbose_log(const GlobalOptions& g, const char* fmt, ...) {
    if (!g.verbose || g.quiet) return;
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fflush(stderr);
}

} // namespace geometron
