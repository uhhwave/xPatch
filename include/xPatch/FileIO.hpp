#pragma once

// Cross-platform read-only file mapping and atomic file replacement.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "xPatch/PatchFormat.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace xpatch {

class MappedFile {
 public:
  explicit MappedFile(const std::filesystem::path& path) {
    const std::string name = path.string();

#ifdef _WIN32
    file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open file: " + name);

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file_, &size) || size.QuadPart < 0) {
      CloseHandle(file_);
      file_ = INVALID_HANDLE_VALUE;
      throw std::runtime_error("cannot determine file size: " + name);
    }
    if (static_cast<uint64_t>(size.QuadPart) > std::numeric_limits<size_t>::max()) {
      CloseHandle(file_);
      file_ = INVALID_HANDLE_VALUE;
      throw std::runtime_error("file too large for this platform: " + name);
    }
    size_ = static_cast<size_t>(size.QuadPart);

    if (size_ != 0) {
      mapping_ = CreateFileMappingW(file_, nullptr, PAGE_READONLY, 0, 0, nullptr);
      if (mapping_ != nullptr) {
        const void* view = MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, size_);
        if (view != nullptr) {
          data_ = static_cast<const uint8_t*>(view);
          mapped_ = true;
        }
      }
    }
#else
    fd_ = open(path.c_str(), O_RDONLY);
    if (fd_ == -1) throw std::runtime_error("cannot open file: " + name);

    struct stat st {};
    if (fstat(fd_, &st) == -1 || st.st_size < 0) {
      close(fd_);
      fd_ = -1;
      throw std::runtime_error("cannot determine file size: " + name);
    }
    size_ = static_cast<size_t>(st.st_size);

    if (size_ != 0) {
      void* view = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
      if (view != MAP_FAILED) {
        data_ = static_cast<const uint8_t*>(view);
        mapped_ = true;
      }
    }
#endif

    if (size_ != 0 && data_ == nullptr) {
      // Mapping is an optimisation, not a requirement (pipes, odd filesystems).
      std::ifstream in(path, std::ios::binary);
      if (!in) {
        Release();
        throw std::runtime_error("cannot read file: " + name);
      }
      owned_.resize(size_);
      in.read(reinterpret_cast<char*>(owned_.data()), static_cast<std::streamsize>(size_));
      if (!in) {
        Release();
        throw std::runtime_error("short read: " + name);
      }
      data_ = owned_.data();
    }
  }

  ~MappedFile() { Release(); }

  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;

  Bytes View() const { return Bytes(data_, size_); }
  uint64_t Size() const { return static_cast<uint64_t>(size_); }

 private:
  void Release() noexcept {
#ifdef _WIN32
    if (mapped_) UnmapViewOfFile(data_);
    if (mapping_ != nullptr) CloseHandle(mapping_);
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    mapping_ = nullptr;
    file_ = INVALID_HANDLE_VALUE;
#else
    if (mapped_) munmap(const_cast<uint8_t*>(data_), size_);
    if (fd_ != -1) close(fd_);
    fd_ = -1;
#endif
    mapped_ = false;
    data_ = nullptr;
  }

  const uint8_t* data_ = nullptr;
  size_t size_ = 0;
  bool mapped_ = false;
  std::vector<uint8_t> owned_;
#ifdef _WIN32
  HANDLE file_ = INVALID_HANDLE_VALUE;
  HANDLE mapping_ = nullptr;
#else
  int fd_ = -1;
#endif
};

class AtomicFileWriter {
 public:
  explicit AtomicFileWriter(const std::filesystem::path& target) : target_(target) {
    temp_ = target;
    temp_ += ".xpatch-tmp";
    out_.open(temp_, std::ios::binary | std::ios::trunc);
    if (!out_) throw std::runtime_error("cannot create output file: " + temp_.string());
  }

  ~AtomicFileWriter() {
    if (!committed_) {
      out_.close();
      std::error_code ec;
      std::filesystem::remove(temp_, ec);
    }
  }

  AtomicFileWriter(const AtomicFileWriter&) = delete;
  AtomicFileWriter& operator=(const AtomicFileWriter&) = delete;

  std::ostream& Stream() { return out_; }

  void Commit() {
    out_.flush();
    if (!out_) throw std::runtime_error("failed while writing output");
    out_.close();
    if (!out_) throw std::runtime_error("failed to close output");

#ifdef _WIN32
    if (!MoveFileExW(temp_.c_str(), target_.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      throw std::runtime_error("cannot replace output file: " + target_.string());
    }
#else
    std::error_code ec;
    std::filesystem::rename(temp_, target_, ec);
    if (ec) throw std::runtime_error("cannot replace output file: " + target_.string() + ": " + ec.message());
#endif
    committed_ = true;
  }

 private:
  std::filesystem::path target_;
  std::filesystem::path temp_;
  std::ofstream out_;
  bool committed_ = false;
};

}  // namespace xpatch
