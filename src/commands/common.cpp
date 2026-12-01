#include "common.h"

#include <cstdarg>
#include <vector>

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

std::string strprintf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    const int n = std::vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    std::string s;
    if (n > 0) {
        std::vector<char> buf(static_cast<size_t>(n) + 1);
        std::vsnprintf(buf.data(), buf.size(), fmt, ap2);
        s.assign(buf.data(), static_cast<size_t>(n));
    }
    va_end(ap2);
    return s;
}

void report_layer_warnings(RunContext& rc, const std::string& label, const io::Layer& layer) {
    if (layer.warnings.empty()) return;
    const size_t max_shown = rc.options.verbose ? layer.warnings.size() : 10;
    for (size_t i = 0; i < layer.warnings.size() && i < max_shown; ++i)
        rc.warning("[" + label + "] " + layer.warnings[i]);
    if (layer.warnings.size() > max_shown)
        rc.warning(strprintf("[%s] ... altri %zu avvisi (usa la modalita' dettagliata per vederli tutti)",
                             label.c_str(), layer.warnings.size() - max_shown));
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

// ----------------------------------------------------------------------- Phase

Phase::Phase(RunContext& rc, std::string label, size_t total) : rc_(rc), label_(std::move(label)), total_(total) {
    last_ = std::chrono::steady_clock::now();
    rc_.progress(label_, 0, total_, false);
}

void Phase::update(size_t done) {
    last_done_ = done;
    if (finished_) return;
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration<double>(now - last_).count() < 0.1) return;
    last_ = now;
    rc_.progress(label_, done, total_, false);
}

void Phase::finish() {
    if (finished_) return;
    finished_ = true;
    rc_.progress(label_, last_done_ > 0 ? last_done_ : total_, total_, true);
}

// ----------------------------------------------------------- ConsoleRunContext

ConsoleRunContext::ConsoleRunContext(const GlobalOptions& g) : RunContext(g), tty_(GEOMETRON_ISATTY(stderr) != 0) {}

void ConsoleRunContext::info(const std::string& msg) {
    if (options.quiet) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (line_open_) { std::fputc('\n', stderr); line_open_ = false; }
    std::fprintf(stdout, "%s\n", msg.c_str());
    std::fflush(stdout);
}

void ConsoleRunContext::warning(const std::string& msg) {
    if (options.quiet) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (line_open_) { std::fputc('\n', stderr); line_open_ = false; }
    std::fprintf(stderr, "avviso: %s\n", msg.c_str());
}

void ConsoleRunContext::detail(const std::string& msg) {
    if (options.quiet || !options.verbose) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (line_open_) { std::fputc('\n', stderr); line_open_ = false; }
    std::fprintf(stderr, "%s\n", msg.c_str());
    std::fflush(stderr);
}

void ConsoleRunContext::progress(const std::string& phase, size_t done, size_t total, bool final_update) {
    if (options.quiet || !options.verbose) return;
    std::lock_guard<std::mutex> lk(mu_);
    const auto now = std::chrono::steady_clock::now();
    if (phase != phase_) {
        phase_ = phase;
        phase_start_ = last_print_ = now;
        if (!final_update) return;
    }
    if (!final_update) {
        // Su console ogni secondo; su file/pipe ogni 10 secondi per non riempire il log.
        const double every = tty_ ? 1.0 : 10.0;
        if (std::chrono::duration<double>(now - last_print_).count() < every) return;
    }
    last_print_ = now;
    const double t = std::chrono::duration<double>(now - phase_start_).count();
    const double pct = total ? 100.0 * double(done) / double(total) : 100.0;
    char eta[64] = "";
    if (!final_update && done > 0 && done < total)
        std::snprintf(eta, sizeof eta, ", circa %.0f s rimanenti", t * double(total - done) / double(done));
    if (total)
        std::fprintf(stderr, "%s[%s] %zu/%zu (%.1f%%) %.1f s%s", tty_ ? "\r" : "", phase.c_str(), done, total, pct, t, eta);
    else
        std::fprintf(stderr, "%s[%s] %zu %.1f s", tty_ ? "\r" : "", phase.c_str(), done, t);
    if (final_update || !tty_) {
        std::fputs(tty_ ? "          \n" : "\n", stderr);
        line_open_ = false;
        phase_.clear();
    }
    else {
        std::fputs("    ", stderr);
        line_open_ = true;
    }
    std::fflush(stderr);
}

} // namespace geometron
