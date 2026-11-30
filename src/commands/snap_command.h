#pragma once

#include "../core/command.h"

namespace geometron {

// geometron snap --lines L.shp --polygons P.shp --tolerance T --output OUT.shp
// Modifica il bordo dei poligoni perche' coincida esattamente con le linee
// (stessi vertici) dove le due geometrie distano meno della tolleranza.
class SnapCommand : public Command {
public:
    std::string name() const override { return "snap"; }
    std::string summary() const override { return "aggancia il bordo dei poligoni ai vertici di linee vicine"; }
    std::string help() const override;
    int run(const std::vector<std::string>& args, const GlobalOptions& global) override;
};

} // namespace geometron
