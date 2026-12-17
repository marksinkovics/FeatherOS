#include "user/apps/files/model.h"

#include "user/apps/files/places.h"

#include <algorithm>

namespace FeatherOS::FilesApp
{

using Desktop::Trash::Error;
using Desktop::Trash::NodeKind;

namespace
{

std::string ParentOf(const std::string& path)
{
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0)
    {
        return "/";
    }
    return path.substr(0, slash);
}

std::string Join(const std::string& folder, const std::string& name)
{
    return folder.empty() || folder.back() != '/' ? folder + "/" + name : folder + name;
}

} // namespace

Model::Model(DirectorySource& source, std::string home)
    : m_source(source), m_home(std::move(home)), m_trash(TrashFolder(m_home)), m_path(m_home)
{
}

Model::~Model()
{
    CloseHandle();
}

void Model::Stop()
{
    CloseHandle();
    if (m_state == Listing::Reading)
    {
        Rebuild();
        m_state = Listing::Idle;
    }
}

void Model::CloseHandle()
{
    if (m_handle != 0)
    {
        m_source.Close(m_handle);
        m_handle = 0;
    }
}

void Model::Start()
{
    CloseHandle();
    m_all.clear();
    m_visible.clear();
    m_more = false;
    m_read = 0;
    m_error = Error::None;
    m_state = Listing::Reading;
    // Shown by its real name, so the places and the operations see where the folder is.
    std::string real;
    Error error = m_source.Resolve(m_path, &real);
    if (error == Error::None)
    {
        m_path = real;
        error = m_source.Open(m_path, &m_handle);
    }
    if (error != Error::None)
    {
        m_handle = 0;
        // The trash folder is made by the first item put in it.
        if (error == Error::NotFound && InTrash())
        {
            m_state = Listing::Done;
            return;
        }
        m_error = error;
        m_state = Listing::Failed;
    }
}

void Model::Visit(const std::string& path, bool remember)
{
    if (remember && path != m_path)
    {
        m_back.push_back(m_path);
        if (m_back.size() > MaxHistory)
        {
            m_back.erase(m_back.begin());
        }
        m_forward.clear();
    }
    m_path = path;
    m_has_selection = false;
    m_selected.clear();
    m_others.clear();
    Start();
}

void Model::GoTo(const std::string& path)
{
    Visit(path, true);
}

void Model::Reload()
{
    // The selection stays: the name is looked for again in the new listing.
    const bool had = m_has_selection;
    const std::string name = m_selected;
    std::vector<std::string> others = std::move(m_others);
    Start();
    m_has_selection = had;
    m_selected = name;
    m_others = std::move(others);
}

bool Model::Back()
{
    if (m_back.empty())
    {
        return false;
    }
    m_forward.push_back(m_path);
    const std::string path = m_back.back();
    m_back.pop_back();
    Visit(path, false);
    return true;
}

bool Model::Forward()
{
    if (m_forward.empty())
    {
        return false;
    }
    m_back.push_back(m_path);
    const std::string path = m_forward.back();
    m_forward.pop_back();
    Visit(path, false);
    return true;
}

bool Model::Up()
{
    if (m_path == "/")
    {
        return false;
    }
    GoTo(ParentOf(m_path));
    return true;
}

bool Model::CanBack() const
{
    return !m_back.empty();
}

bool Model::CanForward() const
{
    return !m_forward.empty();
}

Listing Model::Step(size_t names)
{
    if (m_state != Listing::Reading)
    {
        return m_state;
    }
    std::vector<std::string> batch;
    const Error error = m_source.ReadNames(m_handle, std::min(names, NamesPerStep), &batch);
    if (error != Error::None)
    {
        m_error = error;
        CloseHandle();
        m_state = Listing::Failed;
        Rebuild();
        return m_state;
    }
    if (batch.empty())
    {
        CloseHandle();
        m_state = Listing::Done;
        Rebuild();
        return m_state;
    }
    for (const std::string& name : batch)
    {
        if (m_read >= MaxNamesRead)
        {
            m_more = true;
            break;
        }
        ++m_read;
        if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos)
        {
            continue;
        }
        if (m_all.size() >= MaxItems)
        {
            m_more = true;
            continue;
        }
        Item item;
        item.name = name;
        item.display = Text::Foreign(name, Desktop::Trash::MaxNameBytes);
        item.hidden = name[0] == '.';
        if (m_source.Lstat(Join(m_path, name), &item.info) != Error::None)
        {
            // Gone since it was listed: the listing is a moment, and the name is left out.
            continue;
        }
        item.is_folder = item.info.kind == NodeKind::Directory;
        m_all.push_back(std::move(item));
    }
    if (m_read >= MaxNamesRead)
    {
        CloseHandle();
        m_state = Listing::Done;
    }
    Rebuild();
    return m_state;
}

namespace
{

int CompareNames(const std::string& left, const std::string& right)
{
    const size_t common = std::min(left.size(), right.size());
    for (size_t index = 0; index < common; ++index)
    {
        auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
        const unsigned char a = static_cast<unsigned char>(fold(left[index]));
        const unsigned char b = static_cast<unsigned char>(fold(right[index]));
        if (a != b)
        {
            return a < b ? -1 : 1;
        }
    }
    if (left.size() != right.size())
    {
        return left.size() < right.size() ? -1 : 1;
    }
    return left == right ? 0 : (left < right ? -1 : 1);
}

} // namespace

void Model::Rebuild()
{
    std::vector<Item> sorted = std::move(m_all);
    const SortKey key = m_sort;
    const bool descending = m_descending;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [key, descending](const Item& left, const Item& right)
                     {
                         if (left.is_folder != right.is_folder)
                         {
                             return left.is_folder;
                         }
                         if (!left.is_folder && key != SortKey::Name)
                         {
                             const int64_t a = key == SortKey::Size
                                                   ? static_cast<int64_t>(left.info.size)
                                                   : left.info.modified;
                             const int64_t b = key == SortKey::Size
                                                   ? static_cast<int64_t>(right.info.size)
                                                   : right.info.modified;
                             if (a != b)
                             {
                                 return descending ? a > b : a < b;
                             }
                         }
                         const int order = CompareNames(left.name, right.name);
                         return key == SortKey::Name && descending ? order > 0 : order < 0;
                     });
    m_all = std::move(sorted);
    m_visible.clear();
    for (size_t index = 0; index < m_all.size(); ++index)
    {
        if (m_show_hidden || !m_all[index].hidden)
        {
            m_visible.push_back(index);
        }
    }
}

Listing Model::State() const
{
    return m_state;
}

Error Model::Cause() const
{
    return m_error;
}

bool Model::More() const
{
    return m_more;
}

const std::string& Model::Path() const
{
    return m_path;
}

bool Model::InTrash() const
{
    return m_path == m_trash;
}

size_t Model::Count() const
{
    return m_visible.size();
}

const Item& Model::At(size_t index) const
{
    return m_all[m_visible[index]];
}

bool Model::ShowHidden() const
{
    return m_show_hidden;
}

SortKey Model::Sort() const
{
    return m_sort;
}

bool Model::SortDescending() const
{
    return m_descending;
}

void Model::SetSort(SortKey key, bool descending)
{
    m_sort = key;
    m_descending = descending;
    Rebuild();
}

void Model::SetShowHidden(bool show)
{
    m_show_hidden = show;
    Rebuild();
}

void Model::Select(const std::string& name)
{
    m_selected = name;
    m_others.clear();
    m_has_selection = true;
}

void Model::SelectNames(std::vector<std::string> names, const std::string& lead)
{
    if (names.empty())
    {
        ClearSelection();
        return;
    }
    auto at = std::find(names.begin(), names.end(), lead);
    if (at == names.end())
    {
        at = names.begin();
    }
    m_selected = *at;
    names.erase(at);
    std::sort(names.begin(), names.end());
    m_others = std::move(names);
    m_has_selection = true;
}

void Model::ClearSelection()
{
    m_selected.clear();
    m_others.clear();
    m_has_selection = false;
}

std::vector<size_t> Model::SelectedIndices() const
{
    std::vector<size_t> indices;
    if (!m_has_selection)
    {
        return indices;
    }
    for (size_t index = 0; index < m_visible.size(); ++index)
    {
        const std::string& name = m_all[m_visible[index]].name;
        if (name == m_selected || std::binary_search(m_others.begin(), m_others.end(), name))
        {
            indices.push_back(index);
        }
    }
    return indices;
}

size_t Model::SelectedCount() const
{
    return SelectedIndices().size();
}

int64_t Model::SelectedIndex() const
{
    if (!m_has_selection)
    {
        return -1;
    }
    for (size_t index = 0; index < m_visible.size(); ++index)
    {
        if (m_all[m_visible[index]].name == m_selected)
        {
            return static_cast<int64_t>(index);
        }
    }
    return -1;
}

const Item* Model::Selected() const
{
    const int64_t index = SelectedIndex();
    return index < 0 ? nullptr : &At(static_cast<size_t>(index));
}

} // namespace FeatherOS::FilesApp
