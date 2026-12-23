#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef FEATHEROS_HOST_TEST
#include "libcxx/include/filesystem"
#include "libcxx/include/vector"
#else
#include <filesystem>
#include <vector>
#endif

// NOLINTBEGIN(bugprone-std-namespace-modification)
namespace FEATHEROS_STD_NAMESPACE::filesystem
{

using Text = FEATHEROS_STD_NAMESPACE::string;

namespace
{
vector<Text> Elements(const Text& text)
{
    vector<Text> elements;
    size_t i = 0;
    const size_t n = text.size();
    if (n != 0 && text[0] == '/')
    {
        elements.emplace_back("/");
        while (i < n && text[i] == '/')
        {
            i++;
        }
    }
    while (i < n)
    {
        size_t end = text.find('/', i);
        if (end == string::npos)
        {
            end = n;
        }
        elements.push_back(text.substr(i, end - i));
        size_t next = end;
        while (next < n && text[next] == '/')
        {
            next++;
        }
        if (next > end && next == n)
        {
            elements.emplace_back();
        }
        i = next;
    }
    return elements;
}

Text Join(const vector<Text>& elements, size_t count)
{
    Text text;
    for (size_t i = 0; i < count; i++)
    {
        if (elements[i] == "/")
        {
            text = "/";
            continue;
        }
        if (!text.empty() && text.back() != '/')
        {
            text += '/';
        }
        text += elements[i];
    }
    return text;
}

error_code Errno()
{
    return error_code(errno, system_category());
}

file_status StatusOf(const struct stat& info)
{
    file_type type = file_type::unknown;
    switch (info.st_mode & S_IFMT)
    {
    case S_IFREG:
        type = file_type::regular;
        break;
    case S_IFDIR:
        type = file_type::directory;
        break;
    case S_IFLNK:
        type = file_type::symlink;
        break;
    case S_IFBLK:
        type = file_type::block;
        break;
    case S_IFCHR:
        type = file_type::character;
        break;
    case S_IFIFO:
        type = file_type::fifo;
        break;
    case S_IFSOCK:
        type = file_type::socket;
        break;
    default:
        break;
    }
    return file_status(type, static_cast<perms>(info.st_mode & 07777));
}

file_status Query(const path& target, bool follow, error_code& code)
{
    struct stat info;
    const int result = follow ? stat(target.c_str(), &info) : lstat(target.c_str(), &info);
    if (result != 0)
    {
        if (errno == ENOENT || errno == ENOTDIR)
        {
            code.clear();
            return file_status(file_type::not_found);
        }
        code = Errno();
        return file_status(file_type::none);
    }
    code.clear();
    return StatusOf(info);
}

bool Succeeded(int result, error_code& code)
{
    if (result != 0)
    {
        code = Errno();
        return false;
    }
    code.clear();
    return true;
}

file_time_type TimeOf(time_t seconds)
{
    return file_time_type(
        chrono::duration_cast<file_time_type::duration>(chrono::seconds(seconds)));
}
} // namespace

namespace __detail
{
struct DirectoryStream
{
    DIR* directory = nullptr;
    path base;
    directory_entry entry;
    DirectoryStream() = default;
    DirectoryStream(const DirectoryStream&) = delete;
    DirectoryStream& operator=(const DirectoryStream&) = delete;
    ~DirectoryStream()
    {
        if (directory != nullptr)
        {
            closedir(directory);
        }
    }
    bool Advance()
    {
        const struct dirent* item = readdir(directory);
        while (item != nullptr &&
               (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0))
        {
            item = readdir(directory);
        }
        if (item == nullptr)
        {
            return false;
        }
        entry.assign(base / item->d_name);
        return true;
    }
};

struct RecursiveStream
{
    vector<shared_ptr<DirectoryStream>> stack;
    directory_options options = directory_options::none;
    bool pending = true;
};

bool OpenDirectory(const path& target, DirectoryStream& stream, error_code& code)
{
    stream.directory = opendir(target.c_str());
    if (stream.directory == nullptr)
    {
        code = Errno();
        return false;
    }
    stream.base = target;
    code.clear();
    return true;
}
} // namespace __detail

path& path::operator/=(const path& other)
{
    if (other.has_root_directory())
    {
        text_ = other.text_;
        return *this;
    }
    if (has_filename())
    {
        text_ += '/';
    }
    text_ += other.text_;
    return *this;
}

path& path::remove_filename()
{
    if (has_filename())
    {
        const size_t slash = text_.find_last_of('/');
        text_.erase(slash == string::npos ? 0 : slash + 1);
    }
    return *this;
}

path& path::replace_filename(const path& replacement)
{
    remove_filename();
    return *this /= replacement;
}

path& path::replace_extension(const path& replacement)
{
    text_.erase(text_.size() - extension().text_.size());
    if (!replacement.empty() && replacement.text_[0] != '.')
    {
        text_ += '.';
    }
    text_ += replacement.text_;
    return *this;
}

int path::compare(const path& other) const noexcept
{
    const vector<Text> left = Elements(text_);
    const vector<Text> right = Elements(other.text_);
    const size_t common = left.size() < right.size() ? left.size() : right.size();
    for (size_t i = 0; i < common; i++)
    {
        if (const int order = left[i].compare(right[i]); order != 0)
        {
            return order;
        }
    }
    if (left.size() == right.size())
    {
        return 0;
    }
    return left.size() < right.size() ? -1 : 1;
}

path path::root_directory() const
{
    return has_root_directory() ? path("/") : path();
}

path path::relative_path() const
{
    const size_t first = text_.find_first_not_of('/');
    return first == string::npos ? path() : path(text_.substr(first));
}

path path::parent_path() const
{
    const vector<Text> elements = Elements(text_);
    const bool relative = !elements.empty() && elements.back() != "/";
    if (!relative)
    {
        return *this;
    }
    return path(Join(elements, elements.size() - 1));
}

path path::filename() const
{
    const vector<Text> elements = Elements(text_);
    if (elements.empty() || elements.back() == "/")
    {
        return path();
    }
    return path(elements.back());
}

path path::stem() const
{
    const Text name = filename().text_;
    const size_t dot = name.rfind('.');
    if (name == "." || name == ".." || dot == string::npos || dot == 0)
    {
        return path(name);
    }
    return path(name.substr(0, dot));
}

path path::extension() const
{
    const Text name = filename().text_;
    const size_t dot = name.rfind('.');
    if (name == "." || name == ".." || dot == string::npos || dot == 0)
    {
        return path();
    }
    return path(name.substr(dot));
}

path path::lexically_normal() const
{
    if (text_.empty())
    {
        return path();
    }
    const vector<Text> elements = Elements(text_);
    bool root = false;
    bool trailing = false;
    vector<Text> names;
    for (const Text& element : elements)
    {
        trailing = false;
        if (element == "/")
        {
            root = true;
        }
        else if (element.empty() || element == ".")
        {
            trailing = true;
        }
        else if (element == "..")
        {
            if (!names.empty() && names.back() != "..")
            {
                names.pop_back();
                trailing = true;
            }
            else if (!root)
            {
                names.push_back(element);
            }
        }
        else
        {
            names.push_back(element);
        }
    }
    if (names.empty())
    {
        return root ? path("/") : path(".");
    }
    Text text = root ? "/" : "";
    for (size_t i = 0; i < names.size(); i++)
    {
        if (i != 0)
        {
            text += '/';
        }
        text += names[i];
    }
    if (trailing)
    {
        text += '/';
    }
    return path(text);
}

path path::lexically_relative(const path& base) const
{
    if (is_absolute() != base.is_absolute() || (!has_root_directory() && base.has_root_directory()))
    {
        return path();
    }
    const vector<Text> mine = Elements(text_);
    const vector<Text> other = Elements(base.text_);
    size_t common = 0;
    while (common < mine.size() && common < other.size() && mine[common] == other[common])
    {
        common++;
    }
    if (common == mine.size() && common == other.size())
    {
        return path(".");
    }
    long climb = 0;
    for (size_t i = common; i < other.size(); i++)
    {
        if (other[i] == "..")
        {
            climb--;
        }
        else if (!other[i].empty() && other[i] != ".")
        {
            climb++;
        }
    }
    if (climb < 0 || (climb == 0 && (common == mine.size() || mine[common].empty())))
    {
        return climb < 0 ? path() : path(".");
    }
    path result;
    for (long i = 0; i < climb; i++)
    {
        result /= "..";
    }
    for (size_t i = common; i < mine.size(); i++)
    {
        result /= mine[i];
    }
    return result;
}

path::iterator path::begin() const
{
    return iterator(this, 0);
}

path::iterator path::end() const
{
    return iterator(this, Elements(text_).size());
}

void path::iterator::Load()
{
    const vector<Text> elements = Elements(owner_->text_);
    element_ = index_ < elements.size() ? path(elements[index_]) : path();
}

size_t hash_value(const path& value) noexcept
{
    size_t hash = 1469598103934665603ULL;
    for (const Text& element : Elements(value.native()))
    {
        for (const char c : element)
        {
            hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
        }
        hash = (hash ^ '/') * 1099511628211ULL;
    }
    return hash;
}

file_status status(const path& target, error_code& code) noexcept
{
    return Query(target, true, code);
}

file_status symlink_status(const path& target, error_code& code) noexcept
{
    return Query(target, false, code);
}

path absolute(const path& target, error_code& code)
{
    if (target.is_absolute())
    {
        code.clear();
        return target;
    }
    path result = current_path(code);
    if (code)
    {
        return path();
    }
    result /= target;
    return result;
}

path canonical(const path& target, error_code& code)
{
    char* resolved = realpath(target.c_str(), nullptr);
    if (resolved == nullptr)
    {
        code = Errno();
        return path();
    }
    path result(resolved);
    free(resolved);
    code.clear();
    return result;
}

path weakly_canonical(const path& target, error_code& code)
{
    path whole = absolute(target, code);
    if (code)
    {
        return path();
    }
    const vector<Text> elements = Elements(whole.native());
    size_t keep = elements.size();
    while (keep > 0)
    {
        error_code ignored;
        if (exists(path(Join(elements, keep)), ignored))
        {
            break;
        }
        keep--;
    }
    path result;
    if (keep > 0)
    {
        result = canonical(path(Join(elements, keep)), code);
        if (code)
        {
            return path();
        }
    }
    for (size_t i = keep; i < elements.size(); i++)
    {
        result /= elements[i];
    }
    code.clear();
    return result.lexically_normal();
}

bool copy_file(const path& from, const path& to, copy_options options, error_code& code)
{
    struct stat source;
    if (stat(from.c_str(), &source) != 0)
    {
        code = Errno();
        return false;
    }
    struct stat target;
    if (stat(to.c_str(), &target) == 0)
    {
        const bool newer = source.st_mtime > target.st_mtime;
        if ((options & copy_options::skip_existing) != copy_options::none)
        {
            code.clear();
            return false;
        }
        if ((options & copy_options::update_existing) != copy_options::none && !newer)
        {
            code.clear();
            return false;
        }
        if ((options & (copy_options::overwrite_existing | copy_options::update_existing)) ==
            copy_options::none)
        {
            code = error_code(EEXIST, system_category());
            return false;
        }
    }
    const int in = open(from.c_str(), O_RDONLY);
    if (in < 0)
    {
        code = Errno();
        return false;
    }
    const int out = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, source.st_mode & 0777);
    if (out < 0)
    {
        code = Errno();
        close(in);
        return false;
    }
    constexpr size_t Chunk = 32768;
    char* buffer = static_cast<char*>(malloc(Chunk));
    bool ok = buffer != nullptr;
    if (!ok)
    {
        code = error_code(ENOMEM, system_category());
    }
    while (ok)
    {
        const ssize_t got = read(in, buffer, Chunk);
        if (got == 0)
        {
            break;
        }
        ssize_t sent = 0;
        while (got > 0 && sent < got)
        {
            const ssize_t put = write(out, buffer + sent, static_cast<size_t>(got - sent));
            if (put <= 0)
            {
                ok = false;
                break;
            }
            sent += put;
        }
        if (got < 0 || sent < got)
        {
            ok = false;
        }
        if (!ok && !code)
        {
            code = Errno();
        }
    }
    free(buffer);
    close(in);
    close(out);
    if (ok)
    {
        code.clear();
    }
    return ok;
}

void copy(const path& from, const path& to, copy_options options, error_code& code)
{
    const file_status source =
        (options & (copy_options::copy_symlinks | copy_options::skip_symlinks |
                    copy_options::create_symlinks)) != copy_options::none
            ? symlink_status(from, code)
            : status(from, code);
    if (code)
    {
        return;
    }
    if (!exists(source))
    {
        code = error_code(ENOENT, system_category());
        return;
    }
    if (is_symlink(source))
    {
        if ((options & copy_options::skip_symlinks) != copy_options::none)
        {
            return;
        }
        const path target = read_symlink(from, code);
        if (!code)
        {
            create_symlink(target, to, code);
        }
        return;
    }
    if (is_regular_file(source))
    {
        if ((options & copy_options::directories_only) != copy_options::none)
        {
            return;
        }
        path destination = to;
        if (is_directory(to, code))
        {
            destination /= from.filename();
        }
        if ((options & copy_options::create_symlinks) != copy_options::none)
        {
            create_symlink(absolute(from, code), destination, code);
        }
        else if ((options & copy_options::create_hard_links) != copy_options::none)
        {
            create_hard_link(from, destination, code);
        }
        else
        {
            copy_file(from, destination, options, code);
        }
        return;
    }
    if (!is_directory(source))
    {
        code = error_code(EINVAL, system_category());
        return;
    }
    if (!exists(to, code))
    {
        create_directory(to, code);
    }
    if (code)
    {
        return;
    }
    const bool recursive = (options & copy_options::recursive) != copy_options::none;
    for (directory_iterator it(from, code); !code && it != directory_iterator(); it.increment(code))
    {
        const path& child = it->path();
        const bool nested = is_directory(child, code);
        if (nested && !recursive)
        {
            continue;
        }
        if (!code)
        {
            copy(child, to / child.filename(), options, code);
        }
        if (code)
        {
            return;
        }
    }
}

bool create_directory(const path& target, error_code& code) noexcept
{
    if (mkdir(target.c_str(), 0777) == 0)
    {
        code.clear();
        return true;
    }
    if (errno == EEXIST && is_directory(target, code))
    {
        code.clear();
        return false;
    }
    if (!code)
    {
        code = error_code(EEXIST, system_category());
    }
    return false;
}

bool create_directories(const path& target, error_code& code)
{
    const vector<Text> elements = Elements(target.native());
    bool created = false;
    for (size_t i = 1; i <= elements.size(); i++)
    {
        if (elements[i - 1] == "/" || elements[i - 1].empty() || elements[i - 1] == ".")
        {
            continue;
        }
        if (create_directory(path(Join(elements, i)), code))
        {
            created = true;
        }
        if (code)
        {
            return false;
        }
    }
    code.clear();
    return created;
}

void create_symlink(const path& to, const path& link, error_code& code) noexcept
{
    Succeeded(symlink(to.c_str(), link.c_str()), code);
}

void create_hard_link(const path& to, const path& link, error_code& code) noexcept
{
    Succeeded(::link(to.c_str(), link.c_str()), code);
}

path current_path(error_code& code)
{
    char buffer[PATH_MAX];
    if (getcwd(buffer, sizeof buffer) == nullptr)
    {
        code = Errno();
        return path();
    }
    code.clear();
    return path(buffer);
}

void current_path(const path& target, error_code& code) noexcept
{
    Succeeded(chdir(target.c_str()), code);
}

bool equivalent(const path& first, const path& second, error_code& code) noexcept
{
    struct stat a;
    struct stat b;
    if (stat(first.c_str(), &a) != 0 || stat(second.c_str(), &b) != 0)
    {
        code = Errno();
        return false;
    }
    code.clear();
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

uintmax_t file_size(const path& target, error_code& code) noexcept
{
    struct stat info;
    if (stat(target.c_str(), &info) != 0)
    {
        code = Errno();
        return static_cast<uintmax_t>(-1);
    }
    if (!S_ISREG(info.st_mode))
    {
        code = error_code(S_ISDIR(info.st_mode) ? EISDIR : EINVAL, system_category());
        return static_cast<uintmax_t>(-1);
    }
    code.clear();
    return static_cast<uintmax_t>(info.st_size);
}

uintmax_t hard_link_count(const path& target, error_code& code) noexcept
{
    struct stat info;
    if (stat(target.c_str(), &info) != 0)
    {
        code = Errno();
        return static_cast<uintmax_t>(-1);
    }
    code.clear();
    return static_cast<uintmax_t>(info.st_nlink);
}

bool is_empty(const path& target, error_code& code)
{
    const file_status info = status(target, code);
    if (code)
    {
        return false;
    }
    if (is_directory(info))
    {
        return directory_iterator(target, code) == directory_iterator();
    }
    return file_size(target, code) == 0;
}

file_time_type last_write_time(const path& target, error_code& code) noexcept
{
    struct stat info;
    if (stat(target.c_str(), &info) != 0)
    {
        code = Errno();
        return file_time_type::min();
    }
    code.clear();
    return TimeOf(info.st_mtime);
}

void last_write_time(const path& target, file_time_type time, error_code& code) noexcept
{
    const auto since = time.time_since_epoch();
    const auto seconds = chrono::duration_cast<chrono::seconds>(since);
    struct timespec stamps[2];
    stamps[0].tv_sec = 0;
    stamps[0].tv_nsec = UTIME_OMIT;
    stamps[1].tv_sec = static_cast<time_t>(seconds.count());
    stamps[1].tv_nsec = static_cast<long>((since - seconds).count());
    Succeeded(utimensat(AT_FDCWD, target.c_str(), stamps, 0), code);
}

void permissions(const path& target, perms prms, perm_options options, error_code& code) noexcept
{
    const unsigned bits = static_cast<unsigned>(prms & perms::mask);
    unsigned mode = bits;
    if (static_cast<unsigned>(options & (perm_options::add | perm_options::remove)) != 0)
    {
        struct stat info;
        if (stat(target.c_str(), &info) != 0)
        {
            code = Errno();
            return;
        }
        const unsigned current = info.st_mode & 07777;
        mode = static_cast<unsigned>(options & perm_options::add) != 0 ? current | bits
                                                                       : current & ~bits;
    }
    Succeeded(chmod(target.c_str(), static_cast<mode_t>(mode)), code);
}

path read_symlink(const path& target, error_code& code)
{
    char buffer[PATH_MAX];
    const ssize_t length = readlink(target.c_str(), buffer, sizeof buffer - 1);
    if (length < 0)
    {
        code = Errno();
        return path();
    }
    code.clear();
    return path(Text(buffer, static_cast<size_t>(length)));
}

bool remove(const path& target, error_code& code) noexcept
{
    const file_status info = symlink_status(target, code);
    if (code || !exists(info))
    {
        return false;
    }
    const int result = is_directory(info) ? rmdir(target.c_str()) : unlink(target.c_str());
    return Succeeded(result, code);
}

uintmax_t remove_all(const path& target, error_code& code)
{
    const file_status info = symlink_status(target, code);
    if (code || !exists(info))
    {
        return 0;
    }
    uintmax_t count = 0;
    if (is_directory(info))
    {
        vector<path> children;
        for (directory_iterator it(target, code); !code && it != directory_iterator();
             it.increment(code))
        {
            children.push_back(it->path());
        }
        if (code)
        {
            return count;
        }
        for (const path& child : children)
        {
            count += remove_all(child, code);
            if (code)
            {
                return count;
            }
        }
    }
    if (remove(target, code))
    {
        count++;
    }
    return count;
}

void rename(const path& from, const path& to, error_code& code) noexcept
{
    Succeeded(::rename(from.c_str(), to.c_str()), code);
}

void resize_file(const path& target, uintmax_t size, error_code& code) noexcept
{
    const int handle = open(target.c_str(), O_WRONLY);
    if (handle < 0)
    {
        code = Errno();
        return;
    }
    Succeeded(ftruncate(handle, static_cast<off_t>(size)), code);
    close(handle);
}

path temp_directory_path(error_code& code)
{
    const char* names[] = {"TMPDIR", "TMP", "TEMP", "TMPDIR"};
    path result("/tmp");
    for (const char* name : names)
    {
        if (const char* value = getenv(name); value != nullptr && value[0] != '\0')
        {
            result = value;
            break;
        }
    }
    const file_status info = status(result, code);
    if (!code && !is_directory(info))
    {
        code = error_code(ENOTDIR, system_category());
    }
    return code ? path() : result;
}

void directory_iterator::Open(const path& target, directory_options options, error_code& code)
{
    auto stream = make_shared<__detail::DirectoryStream>();
    if (!__detail::OpenDirectory(target, *stream, code))
    {
        if ((options & directory_options::skip_permission_denied) != directory_options::none &&
            code.value() == EACCES)
        {
            code.clear();
        }
        return;
    }
    if (stream->Advance())
    {
        stream_ = move(stream);
    }
}

const directory_entry& directory_iterator::operator*() const
{
    return stream_->entry;
}

directory_iterator& directory_iterator::increment(error_code& code)
{
    code.clear();
    if (stream_ != nullptr && !stream_->Advance())
    {
        stream_.reset();
    }
    return *this;
}

void recursive_directory_iterator::Open(const path& target, directory_options options,
                                        error_code& code)
{
    auto stream = make_shared<__detail::RecursiveStream>();
    stream->options = options;
    auto first = make_shared<__detail::DirectoryStream>();
    if (!__detail::OpenDirectory(target, *first, code))
    {
        if ((options & directory_options::skip_permission_denied) != directory_options::none &&
            code.value() == EACCES)
        {
            code.clear();
        }
        return;
    }
    if (first->Advance())
    {
        stream->stack.push_back(move(first));
        stream_ = move(stream);
    }
}

const directory_entry& recursive_directory_iterator::operator*() const
{
    return stream_->stack.back()->entry;
}

directory_options recursive_directory_iterator::options() const
{
    return stream_->options;
}

int recursive_directory_iterator::depth() const
{
    return static_cast<int>(stream_->stack.size()) - 1;
}

bool recursive_directory_iterator::recursion_pending() const
{
    return stream_->pending;
}

void recursive_directory_iterator::disable_recursion_pending()
{
    stream_->pending = false;
}

recursive_directory_iterator& recursive_directory_iterator::increment(error_code& code)
{
    code.clear();
    if (stream_ == nullptr)
    {
        return *this;
    }
    __detail::RecursiveStream& state = *stream_;
    const directory_entry current = state.stack.back()->entry;
    bool descend = state.pending;
    if (descend)
    {
        const bool follow = (state.options & directory_options::follow_directory_symlink) !=
                            directory_options::none;
        error_code ignored;
        const file_status kind =
            follow ? status(current.path(), ignored) : symlink_status(current.path(), ignored);
        descend = is_directory(kind);
    }
    state.pending = true;
    if (descend)
    {
        auto child = make_shared<__detail::DirectoryStream>();
        if (__detail::OpenDirectory(current.path(), *child, code))
        {
            if (child->Advance())
            {
                state.stack.push_back(move(child));
                return *this;
            }
        }
        else if ((state.options & directory_options::skip_permission_denied) !=
                     directory_options::none &&
                 code.value() == EACCES)
        {
            code.clear();
        }
        else
        {
            return *this;
        }
    }
    while (!state.stack.empty() && !state.stack.back()->Advance())
    {
        state.stack.pop_back();
    }
    if (state.stack.empty())
    {
        stream_.reset();
    }
    return *this;
}

void recursive_directory_iterator::pop(error_code& code)
{
    code.clear();
    if (stream_ == nullptr)
    {
        return;
    }
    __detail::RecursiveStream& state = *stream_;
    state.stack.pop_back();
    while (!state.stack.empty() && !state.stack.back()->Advance())
    {
        state.stack.pop_back();
    }
    state.pending = true;
    if (state.stack.empty())
    {
        stream_.reset();
    }
}

} // namespace FEATHEROS_STD_NAMESPACE::filesystem
// NOLINTEND(bugprone-std-namespace-modification)
