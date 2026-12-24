#ifndef FEATHEROS_USER_TOOLS_DIFF_ENGINE_H
#define FEATHEROS_USER_TOOLS_DIFF_ENGINE_H

#include <stddef.h>
#include <string>
#include <vector>

namespace FeatherOS::User::Tools
{

// Lines without their newline; *missing_newline says the text did not end in one.
std::vector<std::string> SplitLines(const std::string& text, bool* missing_newline);

// A unified diff of two texts, empty when they are equal. The labels fill the "---" and "+++"
// lines.
std::string UnifiedDiff(const std::string& old_text, const std::string& new_text,
                        const std::string& old_label, const std::string& new_label, size_t context);

// The first byte where two texts differ: 0 when equal, else the 1-based offset and line.
size_t FirstDifference(const std::string& left, const std::string& right, size_t* line);

struct Hunk
{
    long old_start = 0;
    long old_count = 0;
    long new_start = 0;
    long new_count = 0;
    // Each line keeps its marker: ' ', '-' or '+'.
    std::vector<std::string> lines;
    bool old_missing_newline = false;
    bool new_missing_newline = false;
};

struct FilePatch
{
    std::string old_name;
    std::string new_name;
    std::vector<Hunk> hunks;
};

bool ParsePatch(const std::string& text, std::vector<FilePatch>* patches, std::string* error);

// name without its first count slash-separated parts.
std::string StripComponents(const std::string& name, int count);

// Applies the hunks of patch to lines. Each hunk must match exactly, at its stated place or at
// the nearest place within 4096 lines; *offsets get the shift of each applied hunk. False
// names the first failed hunk in error and leaves lines unchanged.
bool ApplyPatch(const FilePatch& patch, bool reverse, std::vector<std::string>* lines,
                bool* missing_newline, std::vector<long>* offsets, std::string* error);

} // namespace FeatherOS::User::Tools

#endif
