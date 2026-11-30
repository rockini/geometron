#include "common.h"

#ifdef _OPENMP
#include <omp.h>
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

} // namespace geometron
