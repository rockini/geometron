#include "command.h"

#include <stdexcept>

namespace geometron {

void CommandRegistry::add(std::unique_ptr<Command> cmd) {
    if (!cmd) return;
    if (find(cmd->name()))
        throw std::logic_error("comando registrato due volte: " + cmd->name());
    commands_.push_back(std::move(cmd));
}

Command* CommandRegistry::find(const std::string& name) const {
    for (const auto& c : commands_)
        if (c->name() == name) return c.get();
    return nullptr;
}

} // namespace geometron
