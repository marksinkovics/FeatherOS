// SPDX-License-Identifier: MIT OR Apache-2.0
#include "fs/filesystem.h"

namespace FeatherDisk
{

std::string_view VolumeLabel::View() const
{
    return {text.data(), length < text.size() ? length : text.size()};
}

VolumeLabel FilesystemType::Label(BlockDevice& /*volume*/)
{
    return {};
}

Status Filesystem::SetAttributes(NodeId /*node*/, const AttributeChanges& /*changes*/)
{
    return std::unexpected(Error::Unsupported);
}

Status Filesystem::ClearSetIdBits(NodeId /*file*/)
{
    return {};
}

Result<std::size_t> Filesystem::Write(NodeId /*file*/, std::uint64_t /*offset*/,
                                      std::span<const std::uint8_t> /*data*/, Reserve /*reserve*/)
{
    return std::unexpected(Error::Unsupported);
}

Result<std::size_t> Filesystem::Write(NodeId file, std::uint64_t offset,
                                      std::span<const std::uint8_t> data)
{
    return Write(file, offset, data, Reserve::Use);
}

Status Filesystem::Truncate(NodeId /*file*/, std::uint64_t /*size*/)
{
    return std::unexpected(Error::Unsupported);
}

Result<NodeId> Filesystem::Create(NodeId /*directory*/, std::string_view /*name*/,
                                  const NewNode& /*node*/)
{
    return std::unexpected(Error::Unsupported);
}

Result<NodeId> Filesystem::MakeDirectory(NodeId /*directory*/, std::string_view /*name*/,
                                         const NewNode& /*node*/)
{
    return std::unexpected(Error::Unsupported);
}

Result<NodeId> Filesystem::Create(NodeId directory, std::string_view name, std::uint32_t mode)
{
    return Create(directory, name, NewNode{mode, 0, 0, Reserve::Use});
}

Result<NodeId> Filesystem::MakeDirectory(NodeId directory, std::string_view name,
                                         std::uint32_t mode)
{
    return MakeDirectory(directory, name, NewNode{mode, 0, 0, Reserve::Use});
}

Status Filesystem::Remove(NodeId /*directory*/, std::string_view /*name*/)
{
    return std::unexpected(Error::Unsupported);
}

Status Filesystem::RemoveDirectory(NodeId /*directory*/, std::string_view /*name*/)
{
    return std::unexpected(Error::Unsupported);
}

Status Filesystem::Rename(NodeId /*from_directory*/, std::string_view /*from_name*/,
                          NodeId /*to_directory*/, std::string_view /*to_name*/,
                          Reserve /*reserve*/)
{
    return std::unexpected(Error::Unsupported);
}

Status Filesystem::Rename(NodeId from_directory, std::string_view from_name, NodeId to_directory,
                          std::string_view to_name)
{
    return Rename(from_directory, from_name, to_directory, to_name, Reserve::Use);
}

Status Filesystem::Link(NodeId /*node*/, NodeId /*directory*/, std::string_view /*name*/,
                        Reserve /*reserve*/)
{
    return std::unexpected(Error::Unsupported);
}

Status Filesystem::Link(NodeId node, NodeId directory, std::string_view name)
{
    return Link(node, directory, name, Reserve::Use);
}

Result<NodeId> Filesystem::SymbolicLink(NodeId /*directory*/, std::string_view /*name*/,
                                        std::string_view /*target*/, const NewNode& /*node*/)
{
    return std::unexpected(Error::Unsupported);
}

Result<NodeId> Filesystem::SymbolicLink(NodeId directory, std::string_view name,
                                        std::string_view target)
{
    return SymbolicLink(directory, name, target, NewNode{0777, 0, 0, Reserve::Use});
}

Result<std::size_t> Filesystem::ReadLink(NodeId /*link*/, std::span<char> /*buffer*/)
{
    return std::unexpected(Error::Unsupported);
}

Status Filesystem::Sync()
{
    return {};
}

Status Filesystem::MakeReadOnly()
{
    return std::unexpected(Error::Unsupported);
}

} // namespace FeatherDisk
