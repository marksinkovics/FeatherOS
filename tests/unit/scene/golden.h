#ifndef FEATHEROS_TESTS_UNIT_SCENE_GOLDEN_H
#define FEATHEROS_TESTS_UNIT_SCENE_GOLDEN_H

#include "scene/scene.h"

#include <string>

namespace FeatherOS::Testing
{

struct GoldenResult
{
    bool ok = false;
    // What went wrong, or what was rewritten; empty when the golden matched.
    std::string message;
};

// Compares `actual` with `<golden_directory>/<name>.tree`. On a difference the text is written to
// `<actual_directory>/<name>.actual.tree` and the message holds the line diff and that path. With
// `update` the golden is written instead and the result is ok. A missing golden fails and names
// the variable.
GoldenResult CompareGolden(const std::string& golden_directory,
                           const std::string& actual_directory, const std::string& name,
                           const std::string& actual, bool update);

// The environment variable that makes ExpectTree write goldens; the toolkit's own tree tests
// read it too.
constexpr const char* UpdateGoldensVariable = "FEATHEROS_UI_UPDATE_TREE";

// The window's tree, popups and tooltips included, against tests/unit/scene/golden/<name>.tree.
// The bounds are left out by default: they follow fonts and layout, which the sheets pin, so a
// golden says what the elements are, not where. A failure is a failed check, not an abort.
void ExpectTree(const UI::Window& window, const std::string& name, bool with_bounds = false);
void ExpectTree(const Scene::Element& element, const std::string& name, bool with_bounds = false);

void ExpectNoElement(Scene& scene, const std::string& path);
void ExpectState(Scene& scene, const std::string& path, UI::State state, bool expected = true);

} // namespace FeatherOS::Testing

#endif
