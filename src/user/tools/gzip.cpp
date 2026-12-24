#include "gzip_codec.h"
#include "tool_io.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    const std::string program = ProgramName(argv[0]);
    bool decompress = program.compare(0, 2, "gu") == 0 || program == "zcat";
    bool to_stdout = program == "zcat";
    bool keep = false;
    bool force = false;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--")
        {
            continue;
        }
        if (a.size() > 1 && a[0] == '-' && a != "-")
        {
            for (const char c : a.substr(1))
            {
                if (c == 'd')
                {
                    decompress = true;
                }
                else if (c == 'c')
                {
                    to_stdout = true;
                }
                else if (c == 'k')
                {
                    keep = true;
                }
                else if (c == 'f')
                {
                    force = true;
                }
                else if (c < '1' || c > '9')
                {
                    if (c != 'n' && c != 'q' && c != 'v')
                    {
                        fprintf(stderr, "%s: unknown option %s\n", program.c_str(), argv[i]);
                        return 2;
                    }
                }
            }
        }
        else
        {
            files.push_back(a);
        }
    }
    if (files.empty())
    {
        files.push_back("-");
        to_stdout = true;
    }
    int status = 0;
    for (const std::string& file : files)
    {
        std::string input;
        if (!ReadAll(file, &input))
        {
            ReportError(program.c_str(), file, errno);
            status = 1;
            continue;
        }
        std::string output;
        std::string error;
        std::string target;
        if (decompress)
        {
            if (!GzipDecompress(input, &output, &error))
            {
                fprintf(stderr, "%s: %s: %s\n", program.c_str(), file.c_str(), error.c_str());
                status = 1;
                continue;
            }
            const size_t dot = file.rfind('.');
            const std::string extension = dot == std::string::npos ? "" : file.substr(dot);
            target = extension == ".gz" || extension == ".z" ? file.substr(0, dot)
                     : extension == ".tgz"                   ? file.substr(0, dot) + ".tar"
                                                             : "";
            if (target.empty() && !to_stdout)
            {
                fprintf(stderr, "%s: %s: unknown suffix\n", program.c_str(), file.c_str());
                status = 1;
                continue;
            }
        }
        else
        {
            struct stat s;
            output = GzipCompress(
                input, file == "-" ? "" : file,
                file != "-" && stat(file.c_str(), &s) == 0 ? static_cast<uint32_t>(s.st_mtime) : 0);
            target = file + ".gz";
        }
        if (to_stdout)
        {
            WriteAll(1, output);
            continue;
        }
        struct stat s;
        if (!force && stat(target.c_str(), &s) == 0)
        {
            fprintf(stderr, "%s: %s already exists\n", program.c_str(), target.c_str());
            status = 1;
            continue;
        }
        unsigned mode = 0644;
        if (stat(file.c_str(), &s) == 0)
        {
            mode = s.st_mode & 0777;
        }
        if (!WriteFile(target, output, mode))
        {
            ReportError(program.c_str(), target, errno);
            status = 1;
            continue;
        }
        if (!keep)
        {
            unlink(file.c_str());
        }
    }
    return status;
}
