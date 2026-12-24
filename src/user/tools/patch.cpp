#include "diff_engine.h"
#include "tool_io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    int strip = 0;
    bool reverse = false;
    bool dry_run = false;
    bool quiet = false;
    std::string patch_file = "-";
    std::string target;
    std::string directory;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto value = [&](size_t skip)
        {
            return a.size() > skip ? a.substr(skip)
                                   : (i + 1 < argc ? std::string(argv[++i]) : std::string());
        };
        if (a.compare(0, 2, "-p") == 0)
        {
            strip = static_cast<int>(strtol(value(2).c_str(), nullptr, 10));
        }
        else if (a == "-R" || a == "--reverse")
        {
            reverse = true;
        }
        else if (a == "--dry-run")
        {
            dry_run = true;
        }
        else if (a == "-s" || a == "--quiet" || a == "--silent" || a == "-N" || a == "-f" ||
                 a == "-t")
        {
            quiet = quiet || a != "-N";
        }
        else if (a.compare(0, 2, "-i") == 0)
        {
            patch_file = value(2);
        }
        else if (a.compare(0, 2, "-d") == 0)
        {
            directory = value(2);
        }
        else if (a.compare(0, 8, "--input=") == 0)
        {
            patch_file = a.substr(8);
        }
        else if (a.size() > 1 && a[0] == '-')
        {
            fprintf(stderr, "patch: unknown option %s\n", argv[i]);
            return 2;
        }
        else
        {
            target = a;
        }
    }
    if (!directory.empty() && chdir(directory.c_str()) != 0)
    {
        ReportError("patch", directory, errno);
        return 2;
    }
    std::string text;
    if (!ReadAll(patch_file, &text))
    {
        ReportError("patch", patch_file, errno);
        return 2;
    }
    std::vector<FilePatch> patches;
    std::string error;
    if (!ParsePatch(text, &patches, &error))
    {
        fprintf(stderr, "patch: %s\n", error.c_str());
        return 2;
    }
    int status = 0;
    for (const FilePatch& patch : patches)
    {
        std::string name = target;
        if (name.empty())
        {
            const std::string old_name = StripComponents(patch.old_name, strip);
            const std::string new_name = StripComponents(patch.new_name, strip);
            struct stat s;
            const bool old_exists =
                patch.old_name != "/dev/null" && stat(old_name.c_str(), &s) == 0;
            name = reverse ? (patch.new_name == "/dev/null" ? old_name : new_name)
                           : (old_exists || patch.new_name == "/dev/null" ? old_name : new_name);
        }
        std::string content;
        const bool exists = ReadAll(name, &content);
        const bool creating = !reverse && (patch.old_name == "/dev/null");
        if (!exists && !creating && !(reverse && patch.new_name == "/dev/null"))
        {
            ReportError("patch", name, errno);
            status = 1;
            continue;
        }
        bool missing_newline = false;
        std::vector<std::string> lines = SplitLines(exists ? content : "", &missing_newline);
        std::vector<long> offsets;
        if (!ApplyPatch(patch, reverse, &lines, &missing_newline, &offsets, &error))
        {
            fprintf(stderr, "patch: %s: %s\n", name.c_str(), error.c_str());
            status = 1;
            continue;
        }
        if (!quiet)
        {
            printf("%s %s\n", dry_run ? "checking file" : "patching file", name.c_str());
            for (size_t h = 0; h < offsets.size(); ++h)
            {
                if (offsets[h] != 0)
                {
                    printf("Hunk #%zu succeeded with offset %ld lines.\n", h + 1, offsets[h]);
                }
            }
        }
        if (dry_run)
        {
            continue;
        }
        const bool removing = (reverse ? patch.old_name : patch.new_name) == "/dev/null";
        if (removing && lines.empty())
        {
            unlink(name.c_str());
            continue;
        }
        std::string out;
        for (size_t l = 0; l < lines.size(); ++l)
        {
            out += lines[l];
            if (l + 1 < lines.size() || !missing_newline)
            {
                out += '\n';
            }
        }
        const size_t slash = name.rfind('/');
        if (slash != std::string::npos && slash > 0)
        {
            MakeDirectories(name.substr(0, slash), 0755);
        }
        if (!WriteFile(name, out, 0644))
        {
            ReportError("patch", name, errno);
            status = 1;
        }
    }
    return status;
}
