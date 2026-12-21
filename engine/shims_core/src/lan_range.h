#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace rt::lan_range {

// Initializes on first call from env vars:
//   GTA6RT_LAN_URL        e.g. "http://192.168.1.106:8765"
//   GTA6RT_LAN_GAME_DIR   e.g. "<Documents>/game"
//   GTA6RT_LAN_CACHE_DIR  e.g. "<Documents>/run/lan_cache"
//   GTA6RT_LAN_STUBS      e.g. "<Documents>/run/lan_stubs.tsv"
// Safe no-op when GTA6RT_LAN_URL is unset.
bool enabled();

// Track opened/closed host fds belonging to Drive::Game package files.
void on_open_fd(int fd, const std::string& host_path);
void on_close_fd(int fd);

// Ensure [offset, offset + bytes) is materialized locally inside a stubbed file
// before calling ::pread(fd, ...). No-op for non-stub fds.
void ensure_range_fd(int fd, uint64_t offset, size_t bytes);

// If a Drive::Game file is missing locally, query HEAD /raw/<rel> on the LAN
// server; when present, create a sparse file at game_dir/<rel> with exact
// Content-Length, register it as a prefix_len=0 stub, and return true.
bool try_materialize_missing(const std::string& rel, const std::string& game_dir, std::string& out_host_path);

}  // namespace rt::lan_range
