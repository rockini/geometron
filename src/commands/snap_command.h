#pragma once

#include "../core/command.h"

namespace geometron {

// geometron snap --lines L --polygons P --tolerance T --output OUT
// Modifica il bordo dei poligoni perche' coincida esattamente con le linee
// (stessi vertici) dove le due geometrie distano meno della tolleranza.
class SnapCommand : public Command {
public:
    std::string name() const override { return "snap"; }
    std::string title() const override { return "Snap poligoni su linee"; }
    std::string summary() const override { return "aggancia il bordo dei poligoni ai vertici di linee vicine"; }
    std::string description() const override;
    std::vector<ParamSpec> params() const override;
    int execute(const ParamValues& values, RunContext& rc) override;
};

} // namespace geometron
