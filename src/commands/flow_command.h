#pragma once

#include "../core/command.h"

namespace geometron {

// geometron flow --area REGIONE --rivers FIUMI --output OUT [--cells BACINI]
// Bacino locale di ogni tratto di fiume (Voronoi dei fiumi ritagliato sull'area,
// terreno piatto) e flusso accumulato lungo il grafo secondo il senso di scorrimento.
class FlowCommand : public Command {
public:
    std::string name() const override { return "flow"; }
    std::string title() const override { return "Flusso del grafo idrografico"; }
    std::string summary() const override { return "bacini locali (Voronoi) e flusso accumulato di un grafo di fiumi"; }
    std::string description() const override;
    std::vector<ParamSpec> params() const override;
    int execute(const ParamValues& values, RunContext& rc) override;
};

} // namespace geometron
