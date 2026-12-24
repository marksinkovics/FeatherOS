#include "gzip_codec.h"
#include "tar_format.h"
#include "tool_io.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

using namespace FeatherOS::User::Tools;

namespace
{

struct Options
{
    bool verbose = false;
    bool gzip = false;
    bool stdout_only = false;
    int strip = 0;
    std::string archive;
};

struct Create
{
    std::string* out;
    const Options* options;
    int status = 0;
};

bool AddEntry(const WalkEntry& walk, void* data)
{
    auto* create = static_cast<Create*>(data);
    struct stat s;
    if (lstat(walk.path.c_str(), &s) != 0)
    {
        ReportError("tar", walk.path, errno);
        create->status = 1;
        return true;
    }
    TarEntry entry;
    entry.name = walk.path;
    while (entry.name.compare(0, 2, "./") == 0 && entry.name.size() > 2)
    {
        entry.name.erase(0, 2);
    }
    entry.mode = s.st_mode & 07777;
    entry.uid = 0;
    entry.gid = 0;
    entry.mtime = s.st_mtime;
    std::string data_bytes;
    if (S_ISDIR(s.st_mode))
    {
        entry.type = '5';
    }
    else if (S_ISLNK(s.st_mode))
    {
        entry.type = '2';
        char buffer[1024];
        const ssize_t length = readlink(walk.path.c_str(), buffer, sizeof(buffer));
        entry.link.assign(buffer, length < 0 ? 0 : static_cast<size_t>(length));
    }
    else if (S_ISREG(s.st_mode))
    {
        if (!ReadAll(walk.path, &data_bytes))
        {
            ReportError("tar", walk.path, errno);
            create->status = 1;
            return true;
        }
        entry.size = data_bytes.size();
    }
    else
    {
        return true;
    }
    if (create->options->verbose)
    {
        fprintf(stderr, "%s\n", entry.name.c_str());
    }
    *create->out += TarHeader(entry);
    *create->out += data_bytes;
    if (!data_bytes.empty())
    {
        *create->out += TarPadding(data_bytes.size());
    }
    return true;
}

std::string Stripped(const std::string& name, int count)
{
    std::string rest = name;
    for (int i = 0; i < count; ++i)
    {
        const size_t slash = rest.find('/');
        if (slash == std::string::npos)
        {
            return "";
        }
        rest.erase(0, slash + 1);
    }
    return rest;
}

} // namespace

int main(int argc, char** argv)
{
    Options options;
    char mode = 0;
    std::vector<std::string> operands;
    std::string directory;
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a.compare(0, 2, "--") == 0)
        {
            if (a == "--gzip" || a == "--gunzip")
            {
                options.gzip = true;
            }
            else if (a.compare(0, 18, "--strip-components") == 0)
            {
                options.strip = static_cast<int>(
                    strtol(a.size() > 19 ? a.c_str() + 19 : argv[++i], nullptr, 10));
            }
            else if (a == "--to-stdout")
            {
                options.stdout_only = true;
            }
            else if (a == "--no-same-owner" || a == "--same-owner" || a == "--no-same-permissions")
            {
            }
            else
            {
                fprintf(stderr, "tar: unknown option %s\n", argv[i]);
                return 2;
            }
            continue;
        }
        const bool bundle = a[0] == '-' || (i == 1 && strchr("cxt", a[0]) != nullptr);
        if (bundle && a != "-")
        {
            if (a[0] == '-')
            {
                a.erase(0, 1);
            }
            for (const char c : a)
            {
                if (c == 'c' || c == 'x' || c == 't')
                {
                    mode = c;
                }
                else if (c == 'z')
                {
                    options.gzip = true;
                }
                else if (c == 'v')
                {
                    options.verbose = true;
                }
                else if (c == 'O')
                {
                    options.stdout_only = true;
                }
                else if (c == 'f')
                {
                    options.archive = i + 1 < argc ? argv[++i] : "";
                }
                else if (c == 'C')
                {
                    directory = i + 1 < argc ? argv[++i] : "";
                }
                else if (c == 'p' || c == 'm' || c == 'o' || c == 'h' || c == 'a' || c == 'k')
                {
                }
                else
                {
                    fprintf(stderr, "tar: unknown option -%c\n", c);
                    return 2;
                }
            }
        }
        else
        {
            operands.push_back(a);
        }
    }
    if (mode == 0 || options.archive.empty())
    {
        fprintf(
            stderr,
            "usage: tar -c|-x|-t [-z] [-v] [-C dir] [--strip-components=N] -f archive [path...]\n");
        return 2;
    }
    if (!directory.empty() && chdir(directory.c_str()) != 0)
    {
        ReportError("tar", directory, errno);
        return 2;
    }
    if (mode == 'c')
    {
        std::string out;
        Create create{&out, &options};
        for (const std::string& path : operands)
        {
            if (!Walk(path, false, AddEntry, &create))
            {
                create.status = 1;
            }
        }
        out += TarEnd();
        if (options.gzip)
        {
            out = GzipCompress(out, "", 0);
        }
        const bool ok =
            options.archive == "-" ? WriteAll(1, out) : WriteFile(options.archive, out, 0644);
        if (!ok)
        {
            ReportError("tar", options.archive, errno);
            return 2;
        }
        return create.status;
    }
    std::string archive;
    if (!ReadAll(options.archive, &archive))
    {
        ReportError("tar", options.archive, errno);
        return 2;
    }
    std::string error;
    if (IsGzip(archive))
    {
        std::string plain;
        if (!GzipDecompress(archive, &plain, &error))
        {
            fprintf(stderr, "tar: %s\n", error.c_str());
            return 2;
        }
        archive.swap(plain);
    }
    std::vector<TarEntry> entries;
    const bool parsed = TarParse(archive, &entries, &error);
    int status = 0;
    for (const TarEntry& entry : entries)
    {
        if (!operands.empty())
        {
            bool wanted = false;
            for (const std::string& op : operands)
            {
                wanted = wanted || entry.name == op ||
                         entry.name.compare(0, op.size() + 1, op + "/") == 0;
            }
            if (!wanted)
            {
                continue;
            }
        }
        if (mode == 't')
        {
            printf("%s\n", entry.name.c_str());
            continue;
        }
        const std::string name = Stripped(entry.name, options.strip);
        if (name.empty() || name == "." || name == "./")
        {
            continue;
        }
        if (name.find("../") != std::string::npos || name[0] == '/')
        {
            fprintf(stderr, "tar: skipping unsafe name %s\n", name.c_str());
            continue;
        }
        if (options.verbose)
        {
            fprintf(stderr, "%s\n", name.c_str());
        }
        if (options.stdout_only)
        {
            if (entry.type == '0')
            {
                WriteAll(1, archive.substr(entry.offset, entry.size));
            }
            continue;
        }
        std::string path = name;
        while (path.size() > 1 && path.back() == '/')
        {
            path.pop_back();
        }
        const size_t slash = path.rfind('/');
        if (slash != std::string::npos && slash > 0)
        {
            MakeDirectories(path.substr(0, slash), 0755);
        }
        bool ok = true;
        if (entry.type == '5')
        {
            ok = MakeDirectories(path, 0755);
            chmod(path.c_str(), entry.mode & 07777);
        }
        else if (entry.type == '2')
        {
            unlink(path.c_str());
            ok = symlink(entry.link.c_str(), path.c_str()) == 0;
        }
        else if (entry.type == '1')
        {
            unlink(path.c_str());
            const std::string source = Stripped(entry.link, options.strip);
            ok = link(source.c_str(), path.c_str()) == 0;
        }
        else if (entry.type == '0')
        {
            unlink(path.c_str());
            ok = WriteFile(path, archive.substr(entry.offset, entry.size), entry.mode & 0777);
            if (ok)
            {
                chmod(path.c_str(), entry.mode & 07777);
            }
        }
        if (!ok)
        {
            ReportError("tar", path, errno);
            status = 2;
        }
        else if (entry.type == '0' || entry.type == '5')
        {
            struct utimbuf times{static_cast<time_t>(entry.mtime),
                                 static_cast<time_t>(entry.mtime)};
            utime(path.c_str(), &times);
        }
    }
    if (!parsed)
    {
        fprintf(stderr, "tar: %s\n", error.c_str());
        return 2;
    }
    return status;
}
