#ifndef FEATHEROS_USER_APPS_VIEWER_HOST_SOURCE_H
#define FEATHEROS_USER_APPS_VIEWER_HOST_SOURCE_H

#include "view.h"

namespace FeatherOS::ViewerApp
{

// Folders and files over the C library.
class HostSource : public Source
{
public:
    bool List(const std::string& folder, std::vector<std::string>* names) override;
    Loaded Load(const std::string& path) override;
};

} // namespace FeatherOS::ViewerApp

#endif
