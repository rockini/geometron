#pragma once

// Gestione del contesto GEOS (API C rientrante, funzioni *_r).
//
// Regola del progetto: tutte le chiamate a GEOS passano per l'API C (geos_c.h),
// mai per l'API C++ (dichiarata instabile). Ogni thread deve usare il proprio
// GEOSContextHandle_t: per questo ogni worker OpenMP crea un GeosContext locale.

#include <geos_c.h>

#include <memory>
#include <string>

namespace geometron {

// Wrapper RAII attorno a GEOSContextHandle_t.
// Raccoglie l'ultimo messaggio di errore/avviso emesso da GEOS su questo contesto.
class GeosContext {
public:
    GeosContext();
    ~GeosContext();

    GeosContext(const GeosContext&) = delete;
    GeosContext& operator=(const GeosContext&) = delete;

    GEOSContextHandle_t handle() const { return handle_; }
    operator GEOSContextHandle_t() const { return handle_; }

    const std::string& last_error() const { return last_error_; }
    const std::string& last_notice() const { return last_notice_; }
    void clear_messages() { last_error_.clear(); last_notice_.clear(); }

    // Versione della libreria GEOS caricata a runtime.
    static const char* geos_version();

private:
    static void on_error(const char* message, void* userdata);
    static void on_notice(const char* message, void* userdata);

    GEOSContextHandle_t handle_ = nullptr;
    std::string last_error_;
    std::string last_notice_;
};

// Deleter per std::unique_ptr di geometrie GEOS.
// Nota: GEOSGeom_destroy_r libera solo memoria; il contesto serve per la
// gestione degli errori, quindi una geometria creata in un contesto puo'
// essere distrutta con un altro contesto (lo usiamo per raccogliere i
// risultati prodotti dai thread OpenMP nel contesto principale).
struct GeomDeleter {
    GEOSContextHandle_t ctx = nullptr;
    void operator()(GEOSGeometry* g) const { if (g) GEOSGeom_destroy_r(ctx, g); }
};
using GeomPtr = std::unique_ptr<GEOSGeometry, GeomDeleter>;

inline GeomPtr make_geom(GEOSContextHandle_t ctx, GEOSGeometry* g) { return GeomPtr(g, GeomDeleter{ ctx }); }

struct PreparedDeleter {
    GEOSContextHandle_t ctx = nullptr;
    void operator()(const GEOSPreparedGeometry* g) const { if (g) GEOSPreparedGeom_destroy_r(ctx, g); }
};
using PreparedPtr = std::unique_ptr<const GEOSPreparedGeometry, PreparedDeleter>;

struct STRtreeDeleter {
    GEOSContextHandle_t ctx = nullptr;
    void operator()(GEOSSTRtree* t) const { if (t) GEOSSTRtree_destroy_r(ctx, t); }
};
using STRtreePtr = std::unique_ptr<GEOSSTRtree, STRtreeDeleter>;

} // namespace geometron
