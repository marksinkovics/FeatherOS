#ifndef FEATHEROS_USER_APPS_DOCS_SAMPLES_H
#define FEATHEROS_USER_APPS_DOCS_SAMPLES_H

#include <string>
#include <string_view>

namespace FeatherOS::DocsApp
{

constexpr char SamplesRoot[] = "/opt/share/samples";
constexpr char WorkRoot[] = "/opt/work";

constexpr unsigned MaxSampleEntries = 400;
constexpr unsigned MaxSampleDepth = 8;

// Makes `<work>/<name>` from `<shipped>/<name>` unless it is there already. Returns true when the
// folder exists afterwards; otherwise `error` says why. Links and special files are skipped.
bool EnsureSample(std::string_view name, const std::string& shipped, const std::string& work,
                  std::string* error);

} // namespace FeatherOS::DocsApp

#endif
