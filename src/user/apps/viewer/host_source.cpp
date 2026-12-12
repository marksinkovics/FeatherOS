#include "host_source.h"

#include "user/ui/document.h"

#include <dirent.h>

#include <memory>

namespace FeatherOS::ViewerApp
{

bool HostSource::List(const std::string& folder, std::vector<std::string>* names)
{
    DIR* directory = opendir(folder.c_str());
    if (directory == nullptr)
    {
        return false;
    }
    while (const dirent* entry = readdir(directory))
    {
        names->push_back(entry->d_name);
    }
    closedir(directory);
    return true;
}

Loaded HostSource::Load(const std::string& path)
{
    const std::unique_ptr<UI::Document> document = UI::DocumentFactory::FromPath(path, false);
    if (document == nullptr)
    {
        Loaded loaded;
        loaded.problem = Problem::Unreadable;
        return loaded;
    }
    return LoadDocument(*document);
}

} // namespace FeatherOS::ViewerApp
