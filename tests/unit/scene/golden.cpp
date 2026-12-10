#include "scene/golden.h"

#include "scene/diff.h"

#include "user/ui/semantic.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace FeatherOS::Testing
{

namespace
{

bool Read(const std::string& path, std::string* text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return false;
    }
    std::ostringstream content;
    content << file.rdbuf();
    *text = content.str();
    return true;
}

bool Write(const std::string& path, const std::string& text)
{
    std::error_code ignored;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ignored);
    std::ofstream file(path, std::ios::binary);
    file << text;
    return static_cast<bool>(file);
}

} // namespace

GoldenResult CompareGolden(const std::string& golden_directory,
                           const std::string& actual_directory, const std::string& name,
                           const std::string& actual, bool update)
{
    const std::string golden_path = golden_directory + "/" + name + ".tree";
    const std::string actual_path = actual_directory + "/" + name + ".actual.tree";
    std::string expected;
    const bool found = Read(golden_path, &expected);
    if (found && expected == actual)
    {
        return {true, ""};
    }
    if (update)
    {
        if (!Write(golden_path, actual))
        {
            return {false, "cannot write the golden " + golden_path};
        }
        return {true, std::string(found ? "golden rewritten: " : "golden written: ") + golden_path};
    }
    Write(actual_path, actual);
    if (!found)
    {
        return {false, "no golden " + golden_path + "; set " + UpdateGoldensVariable +
                           "=1 to write it from the actual tree, kept in " + actual_path};
    }
    return {false, "tree differs from " + golden_path + " (" + UpdateGoldensVariable +
                       "=1 rewrites it; the actual tree is in " + actual_path + ")\n" +
                       LineDiff(expected, actual)};
}

void ExpectTree(const UI::Window& window, const std::string& name, bool with_bounds)
{
    const GoldenResult result = CompareGolden(
        FEATHEROS_SCENE_GOLDEN_DIRECTORY, FEATHEROS_SCENE_ACTUAL_DIRECTORY, name,
        UI::DumpTree(window, with_bounds), std::getenv(UpdateGoldensVariable) != nullptr);
    if (!result.ok)
    {
        FAIL_CHECK(result.message);
    }
    else if (!result.message.empty())
    {
        WARN(result.message);
    }
}

void ExpectTree(const Scene::Element& element, const std::string& name, bool with_bounds)
{
    REQUIRE(element.window != nullptr);
    ExpectTree(*element.window, name, with_bounds);
}

void ExpectNoElement(Scene& scene, const std::string& path)
{
    const std::vector<Scene::Element> found = scene.Search(path);
    if (!found.empty())
    {
        FAIL_CHECK("expected no element at " << path << ", found " << found.size());
    }
}

void ExpectState(Scene& scene, const std::string& path, UI::State state, bool expected)
{
    const Scene::Element element = scene.Find(path);
    if (element.Has(state) != expected)
    {
        FAIL_CHECK(path << (expected ? " lacks" : " has") << " the state " << UI::StateName(state)
                        << "; its states are " << element.states);
    }
}

} // namespace FeatherOS::Testing
