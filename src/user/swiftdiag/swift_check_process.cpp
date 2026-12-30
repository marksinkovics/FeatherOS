#include "../editor/process_run.h"
#include "swift_check.h"

namespace FeatherOS::SwiftDiag
{

namespace
{

class RunProcess : public CheckProcess
{
public:
    bool Start(const std::vector<std::string>& argv, const std::string& directory,
               std::string* error) override
    {
        return m_run.Start(argv, directory, Editor::ToolEnvironment(), error);
    }
    bool Poll(std::string* output) override
    {
        return m_run.Poll(output);
    }
    int ExitStatus() const override
    {
        return m_run.ExitStatus();
    }
    void Kill() override
    {
        m_run.Kill();
    }

private:
    Editor::ProcessRun m_run;
};

} // namespace

SwiftChecker::Factory DefaultCheckProcessFactory()
{
    return [] { return std::unique_ptr<CheckProcess>(new RunProcess()); };
}

} // namespace FeatherOS::SwiftDiag
