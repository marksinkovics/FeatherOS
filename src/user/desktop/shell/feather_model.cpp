#include "user/desktop/shell/feather_model.h"

#include "user/desktop/shell/commands.h"

#include <string>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

namespace
{

BarRow Separator()
{
    BarRow row;
    row.kind = BarRowKind::Separator;
    return row;
}

// A row for a command of the registry: its name, and its reason while it is not available.
BarRow CommandRow(const std::vector<Command>& commands, const CommandContext& context,
                  std::string_view id)
{
    BarRow row;
    row.command = id;
    for (const Command& command : commands)
    {
        if (command.id == id)
        {
            row.label = Text::Foreign(command.name);
            row.enabled = IsAvailable(command, context);
            if (!row.enabled)
            {
                row.reason = command.unavailable_reason;
            }
            return row;
        }
    }
    row.label = Text::Foreign(id);
    row.reason = "No such command";
    return row;
}

} // namespace

BarMenu BuildFeatherMenu(const Session::Registry& registry)
{
    const CommandContext context;
    const std::vector<Command> commands = QCommands(context);

    BarRow settings;
    settings.label = Text::Foreign("System Settings…");
    settings.command = BarCommandOpenSettings;
    settings.enabled = registry.Find("settings") != nullptr;
    if (!settings.enabled)
    {
        settings.reason = FeatherNeedsSettings;
    }

    BarRow force_quit;
    force_quit.label = Text::Foreign("Force Quit…");
    force_quit.command = BarCommandForceQuitList;
    force_quit.enabled = true;
    force_quit.keys = Text::Foreign("Super+Alt+Esc");

    BarMenu menu;
    menu.title = Text::Foreign("Feather");
    menu.rows = {CommandRow(commands, context, "system.about"),
                 Separator(),
                 std::move(settings),
                 std::move(force_quit),
                 Separator(),
                 CommandRow(commands, context, "session.lock"),
                 CommandRow(commands, context, "session.sleep"),
                 Separator(),
                 CommandRow(commands, context, "session.restart"),
                 CommandRow(commands, context, "session.shutdown"),
                 CommandRow(commands, context, "session.logout")};
    return menu;
}

} // namespace FeatherOS::Desktop::Shell
