#include "geos_context.h"

#include <stdexcept>

namespace geometron {

GeosContext::GeosContext() {
    handle_ = GEOS_init_r();
    if (!handle_)
        throw std::runtime_error("impossibile inizializzare il contesto GEOS");
    GEOSContext_setErrorMessageHandler_r(handle_, &GeosContext::on_error, this);
    GEOSContext_setNoticeMessageHandler_r(handle_, &GeosContext::on_notice, this);
}

GeosContext::~GeosContext() {
    if (handle_) GEOS_finish_r(handle_);
}

const char* GeosContext::geos_version() { return GEOSversion(); }

void GeosContext::on_error(const char* message, void* userdata) {
    auto* self = static_cast<GeosContext*>(userdata);
    if (self && message) self->last_error_ = message;
}

void GeosContext::on_notice(const char* message, void* userdata) {
    auto* self = static_cast<GeosContext*>(userdata);
    if (self && message) self->last_notice_ = message;
}

} // namespace geometron
