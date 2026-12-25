#include "filesystem/node_file.h"

#include <format>
#include <shared_mutex>

#include <rex/filesystem/file_system_error.h>
#include <rex/filesystem/file_stat.h>
#include <rex/filesystem/file_open.h>
#include <rex/filesystem/directory.h>
#include <rex/string/path.h>

#include "filesystem/provider.h"

namespace rex::filesystem {

NodeFile::NodeFile(Node& node, Access access, std::unique_ptr<NodeStream> stream)
    : provider_(node.GetProvider().shared_from_this()),
      node_(&node),
      access_(access),
      stream_(std::move(stream)) {
  node_->AddOpen();
}

NodeFile::~NodeFile() {
  stream_.reset();
  node_->ReleaseOpen();
}

FileStat NodeFile::GetInfo() const {
  const std::shared_lock operation(*provider_);
  return node_->GetInfo();
}

void NodeFile::Refresh() {
  const std::shared_lock operation(*provider_);
  node_->Refresh();
}

VolumeStat NodeFile::GetVolume() const {
  const std::shared_lock operation(*provider_);
  return node_->GetProvider().GetVolume();
}

Result<size_t> NodeFile::Read(std::span<u8> buffer, u64 offset) {
  const std::shared_lock operation(*provider_);
  return stream_->Read(buffer, offset);
}

Result<size_t> NodeFile::Write(std::span<const u8> buffer, u64 offset) {
  const std::shared_lock operation(*provider_);
  return stream_->Write(buffer, offset);
}

Result<void> NodeFile::SetLength(u64 length) {
  const std::shared_lock operation(*provider_);
  return stream_->SetLength(length);
}

Result<void> NodeFile::Flush() {
  const std::shared_lock operation(*provider_);
  return stream_->Flush();
}

Result<void> NodeFile::SetAttributes(FileAttributes attributes) {
  const std::shared_lock operation(*provider_);
  return node_->SetAttributes(attributes);
}

Result<void> NodeFile::SetTimes(const FileTimes& times) {
  const std::shared_lock operation(*provider_);
  return node_->SetTimes(times);
}

void NodeFile::SetDeleteOnClose(bool delete_on_close) {
  const std::shared_lock operation(*provider_);
  node_->SetDeleteOnClose(delete_on_close);
}

Result<std::unique_ptr<IDirectory>> NodeFile::List(std::string_view pattern) {
  const std::shared_lock operation(*provider_);
  if (!node_->IsDirectory()) {
    return Err<std::unique_ptr<IDirectory>>(
        BuildError(FileSystemError::kNotDirectory,
                   std::format("'{}' is not a directory", node_->GetAbsolutePath())));
  }
  return std::unique_ptr<IDirectory>(std::make_unique<NodeDirectory>(*node_, pattern));
}

Result<std::span<const u8>> NodeFile::View() {
  const std::shared_lock operation(*provider_);
  return stream_->View();
}

NodeDirectory::NodeDirectory(Node& node, std::string_view pattern)
    : provider_(node.GetProvider().shared_from_this()), node_(&node), matcher_(pattern) {
  node_->AddOpen();
  // A search for one name finds what an open of it finds: a file that appeared while mounted has no
  // node until it is asked for (a song added while the game runs, whose music the game searches for
  // before it opens it).
  if (!pattern.empty() && pattern.find_first_of("*?<>\"\\") == std::string_view::npos &&
      node_->IsDirectory() && !node_->GetChild(pattern)) {
    (void)provider_->Resolve(string::utf8_join_guest_paths(node_->GetPath(), pattern));
  }
}

NodeDirectory::~NodeDirectory() {
  node_->ReleaseOpen();
}

std::optional<FileStat> NodeDirectory::Next() {
  const std::shared_lock operation(*provider_);
  Node* child = node_->IterateChildren(matcher_, &index_);
  if (!child) {
    return std::nullopt;
  }
  return child->GetInfo();
}

}  // namespace rex::filesystem
