#include "user/apps/tasks/services.h"

#include "user/init_config.h"

#include <algorithm>
#include <memory>

namespace FeatherOS::TasksApp
{

namespace
{

namespace Init = FeatherOS::User::Init;

const Init::Reporter Quiet = {[](void*, uint64_t) {}, [](void*, const Init::Service&) {}, nullptr};

const char* PolicyWord(Init::Policy policy)
{
    switch (policy)
    {
    case Init::Policy::Once:
        return "Once";
    case Init::Policy::Respawn:
        return "Respawn";
    case Init::Policy::Console:
        return "Console";
    case Init::Policy::Login:
        return "Login";
    }
    return "";
}

} // namespace

std::vector<ServiceInfo> ListServices(const std::string& built_in, const std::string& disabled,
                                      const std::vector<std::string>& files,
                                      const std::vector<std::string>& running)
{
    auto config = std::make_unique<Init::Configuration>();
    Init::AddBuiltIn(config.get(), built_in.data(), built_in.size(), Quiet);
    Init::DisableBuiltIns(config.get(), disabled.data(), disabled.size(), Quiet);
    for (const std::string& file : files)
    {
        Init::AddServiceFile(config.get(), file.data(), file.size(), Quiet);
    }
    std::vector<ServiceInfo> services;
    for (uint32_t index = 0; index < config->service_count; ++index)
    {
        const Init::Service& service = config->services[index];
        if (service.disabled)
        {
            continue;
        }
        char program[64];
        Init::ProgramName(service, program, sizeof(program));
        ServiceInfo info;
        info.name = program;
        info.kind = PolicyWord(service.policy);
        if (service.terminal[0] != '\0')
        {
            info.kind += std::string(" ") + service.terminal;
        }
        const bool alive = std::find(running.begin(), running.end(), info.name) != running.end();
        info.state = alive                                  ? "Running"
                     : service.policy == Init::Policy::Once ? "Ran at start"
                                                            : "Stopped";
        services.push_back(std::move(info));
    }
    return services;
}

} // namespace FeatherOS::TasksApp
