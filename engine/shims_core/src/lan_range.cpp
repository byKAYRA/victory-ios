#include "lan_range.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rt::lan_range {
namespace {

constexpr uint64_t kBlockSize = 256ull * 1024ull;
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
constexpr uint64_t kMaxCoalesceBlocks = 4;   // 1 MiB max per Range GET on iOS
#else
constexpr uint64_t kMaxCoalesceBlocks = 16;  // 4 MiB max per Range GET
#endif
constexpr size_t kMaxHttpBodyBytes = 16u << 20;
constexpr int64_t kNegativeCacheTtlMs = 30000;
constexpr size_t kFastFdCap = 1024;
constexpr size_t kMaxIdleSockets = 8;
constexpr size_t kBitmapHeaderBytes = 24;
constexpr char kBitmapMagic[8] = {'L', 'A', 'N', 'B', 'M', '0', '0', '1'};

std::string lower_ascii_str(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

uint64_t fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

uint64_t inode_key(const struct stat& st) {
    return (static_cast<uint64_t>(st.st_dev) << 32) ^ static_cast<uint64_t>(st.st_ino);
}

std::string encode_path_segments(const std::string& rel) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(rel.size() + 16);
    for (unsigned char c : rel) {
        if (c == '\\' || c == '/') {
            out.push_back('/');
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0f]);
        }
    }
    return out;
}

bool parse_http_url(const std::string& url, std::string& host, std::string& port, std::string& base_path) {
    const std::string scheme = "http://";
    if (url.rfind(scheme, 0) != 0) return false;
    std::string rest = url.substr(scheme.size());
    while (!rest.empty() && rest.back() == '/') rest.pop_back();
    const size_t slash = rest.find('/');
    const std::string hostport = slash == std::string::npos ? rest : rest.substr(0, slash);
    base_path = slash == std::string::npos ? std::string() : rest.substr(slash);
    const size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        host = hostport.substr(0, colon);
        port = hostport.substr(colon + 1);
    } else {
        host = hostport;
        port = "80";
    }
    return !host.empty() && !port.empty();
}

bool should_skip_missing_probe(const std::string& rel) {
    if (rel.empty()) return true;
    const std::string lo = lower_ascii_str(rel);
    auto ends_with = [&](const char* suffix) {
        const size_t n = std::strlen(suffix);
        return lo.size() >= n && lo.compare(lo.size() - n, n, suffix) == 0;
    };
    if (ends_with(".dll") || ends_with(".exe") || ends_with(".pdb") ||
        ends_with(".dmp") || ends_with(".log") || ends_with(".tmp") ||
        ends_with(".vvfs") || ends_with(".rpftoc")) {
        return true;
    }
    return false;
}

struct StubFile {
    std::string rel;
    std::string host_path;
    uint64_t orig_size = 0;
    uint32_t prefix_len = 0;
    uint64_t num_blocks = 0;
    std::mutex mu;
    std::condition_variable cv;
    std::vector<uint8_t> bitmap;
    std::unordered_set<uint64_t> inflight;
    int rw_fd = -1;
    int bm_fd = -1;
    bool logged_first_fetch = false;
    uint64_t fetched_bytes = 0;

    bool bit_get(uint64_t b) const {
        const size_t idx = static_cast<size_t>(b >> 3);
        if (idx >= bitmap.size()) return true;
        return (bitmap[idx] & (1u << (b & 7))) != 0;
    }

    void bit_set_locked(uint64_t b) {
        const size_t idx = static_cast<size_t>(b >> 3);
        if (idx >= bitmap.size()) return;
        const uint8_t mask = static_cast<uint8_t>(1u << (b & 7));
        if ((bitmap[idx] & mask) != 0) return;
        bitmap[idx] |= mask;
        if (bm_fd >= 0) {
            const uint8_t val = bitmap[idx];
            (void)::pwrite(bm_fd, &val, 1, static_cast<off_t>(kBitmapHeaderBytes + idx));
        }
    }
};

struct State {
    std::once_flag init_once;
    bool active = false;
    std::string host;
    std::string port;
    std::string base_path;
    std::string game_dir;
    std::string cache_dir;
    std::string stubs_tsv;

    std::mutex pool_mu;
    std::vector<int> idle_fds;
    std::atomic<uint32_t> conn_failures{0};
    std::atomic<int64_t> backoff_until_ms{0};
    std::atomic<uint32_t> error_logs{0};
    std::atomic<uint64_t> total_fetched_bytes{0};
    std::atomic<uint64_t> last_milestone_mb{0};

    std::mutex reg_mu;
    std::unordered_map<std::string, StubFile*> by_rel;
    std::unordered_map<uint64_t, StubFile*> by_inode;
    std::unordered_map<std::string, int64_t> missing_404;
    std::unordered_set<std::string> materializing;
    std::condition_variable mat_cv;
    std::atomic<StubFile*> fast_fd[kFastFdCap]{};
    std::unordered_map<int, StubFile*> slow_fd;
    std::atomic<bool> has_stubs{false};
};

State& state() {
    static auto* s = new State;
    return *s;
}

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void log_err_limited(const std::string& msg) {
    if (state().error_logs.fetch_add(1, std::memory_order_relaxed) < 24) {
        std::fprintf(stderr, "[lan-range] %s\n", msg.c_str());
    }
}

void record_conn_ok() {
    state().conn_failures.store(0, std::memory_order_relaxed);
}

void record_conn_fail() {
    const uint32_t n = state().conn_failures.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n >= 5) {
        state().backoff_until_ms.store(now_ms() + 2000, std::memory_order_relaxed);
        state().conn_failures.store(0, std::memory_order_relaxed);
    }
}

bool in_backoff() {
    const int64_t until = state().backoff_until_ms.load(std::memory_order_relaxed);
    return until > 0 && now_ms() < until;
}

int connect_socket(int* out_errno = nullptr) {
    State& st = state();
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(st.host.c_str(), st.port.c_str(), &hints, &res) != 0 || !res) {
        if (out_errno) *out_errno = errno ? errno : EHOSTUNREACH;
        record_conn_fail();
        return -1;
    }
    int fd = -1;
    int last_err = 0;
    for (auto* p = res; p; p = p->ai_next) {
        const int cand = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (cand < 0) {
            last_err = errno;
            continue;
        }
        const int flags = ::fcntl(cand, F_GETFL, 0);
        if (flags >= 0) ::fcntl(cand, F_SETFL, flags | O_NONBLOCK);
        int rc = ::connect(cand, p->ai_addr, p->ai_addrlen);
        if (rc < 0 && errno == EINPROGRESS) {
            struct pollfd pfd{};
            pfd.fd = cand;
            pfd.events = POLLOUT;
            rc = ::poll(&pfd, 1, 5000);
            if (rc > 0) {
                int so_err = 0;
                socklen_t len = sizeof(so_err);
                if (::getsockopt(cand, SOL_SOCKET, SO_ERROR, &so_err, &len) == 0 && so_err == 0) {
                    rc = 0;
                } else {
                    last_err = so_err ? so_err : ECONNREFUSED;
                    rc = -1;
                }
            } else {
                last_err = (rc == 0) ? ETIMEDOUT : errno;
                rc = -1;
            }
        } else if (rc < 0) {
            last_err = errno;
        }
        if (rc == 0) {
            if (flags >= 0) ::fcntl(cand, F_SETFL, flags);
            struct timeval rtv{15, 0};
            struct timeval stv{5, 0};
            ::setsockopt(cand, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
            ::setsockopt(cand, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
#ifdef SO_NOSIGPIPE
            int yes = 1;
            ::setsockopt(cand, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
#endif
            fd = cand;
            break;
        }
        ::close(cand);
    }
    ::freeaddrinfo(res);
    if (fd < 0) {
        if (out_errno) *out_errno = last_err;
        record_conn_fail();
    } else {
        record_conn_ok();
    }
    return fd;
}

int take_socket(int* out_errno = nullptr) {
    State& st = state();
    {
        std::lock_guard lock(st.pool_mu);
        if (!st.idle_fds.empty()) {
            const int fd = st.idle_fds.back();
            st.idle_fds.pop_back();
            return fd;
        }
    }
    return connect_socket(out_errno);
}

void return_socket(int fd, bool healthy) {
    if (fd < 0) return;
    if (!healthy) {
        ::close(fd);
        return;
    }
    State& st = state();
    std::lock_guard lock(st.pool_mu);
    if (st.idle_fds.size() < kMaxIdleSockets) {
        st.idle_fds.push_back(fd);
    } else {
        ::close(fd);
    }
}

bool send_all(int fd, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        const ssize_t n = ::send(fd, data + sent, len - sent, flags);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

struct HttpResp {
    int status = 0;
    uint64_t content_length = 0;
    bool has_content_length = false;
    bool close_conn = false;
    std::vector<uint8_t> body;
    std::string err_detail;
};

bool do_http(const char* method, const std::string& rel, bool has_range, uint64_t start, uint64_t end,
             HttpResp& resp, bool skip_body) {
    if (in_backoff()) {
        resp.err_detail = "backoff";
        return false;
    }
    State& st = state();
    const std::string path = st.base_path + "/raw/" + encode_path_segments(rel);
    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n"
        << "Host: " << st.host << ":" << st.port << "\r\n"
        << "Accept-Encoding: identity\r\n"
        << "Connection: keep-alive\r\n";
    if (has_range) {
        req << "Range: bytes=" << start << "-" << end << "\r\n";
    }
    req << "\r\n";
    const std::string req_str = req.str();

    std::string last_err = "unknown";
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (attempt >= 2) ::usleep(150000);
        int conn_err = 0;
        const int fd = (attempt == 0) ? take_socket(&conn_err) : connect_socket(&conn_err);
        if (fd < 0) {
            last_err = "connect errno=" + std::to_string(conn_err);
            continue;
        }
        if (!send_all(fd, req_str.data(), req_str.size())) {
            last_err = "send errno=" + std::to_string(errno);
            return_socket(fd, false);
            continue;
        }
        std::string hdr_buf;
        hdr_buf.reserve(512);
        char tmp[4096];
        size_t hdr_end = std::string::npos;
        bool rx_err = false;
        int rx_errno = 0;
        while (hdr_end == std::string::npos && hdr_buf.size() < 65536) {
            const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                rx_errno = errno;
                rx_err = true;
                break;
            }
            if (n == 0) {
                rx_err = true;
                break;
            }
            hdr_buf.append(tmp, static_cast<size_t>(n));
            hdr_end = hdr_buf.find("\r\n\r\n");
        }
        if (rx_err || hdr_end == std::string::npos) {
            last_err = "recv_hdr errno=" + std::to_string(rx_errno) + " bytes=" + std::to_string(hdr_buf.size());
            return_socket(fd, false);
            continue;
        }

        resp = HttpResp{};
        const std::string hdrs = hdr_buf.substr(0, hdr_end);
        const size_t body_off = hdr_end + 4;
        size_t line_start = 0;
        bool first_line = true;
        while (line_start < hdrs.size()) {
            size_t line_end = hdrs.find("\r\n", line_start);
            if (line_end == std::string::npos) line_end = hdrs.size();
            const std::string line = hdrs.substr(line_start, line_end - line_start);
            line_start = line_end + 2;
            if (first_line) {
                first_line = false;
                const size_t sp = line.find(' ');
                if (sp != std::string::npos) {
                    resp.status = std::atoi(line.c_str() + sp + 1);
                }
                continue;
            }
            const size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            const std::string key = lower_ascii_str(line.substr(0, colon));
            std::string val = line.substr(colon + 1);
            while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(val.begin());
            while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.pop_back();
            if (key == "content-length") {
                resp.content_length = static_cast<uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
                resp.has_content_length = true;
            } else if (key == "connection") {
                if (lower_ascii_str(val).find("close") != std::string::npos) resp.close_conn = true;
            }
        }

        if (resp.status == 0 || !resp.has_content_length) {
            last_err = "bad_hdr status=" + std::to_string(resp.status);
            return_socket(fd, false);
            continue;
        }

        if (skip_body || resp.content_length == 0) {
            return_socket(fd, !resp.close_conn);
            record_conn_ok();
            return true;
        }

        if (resp.content_length > kMaxHttpBodyBytes) {
            resp.err_detail = "body_too_large=" + std::to_string(resp.content_length);
            return_socket(fd, false);
            return false;
        }
        const size_t want = static_cast<size_t>(resp.content_length);
        resp.body.resize(want);
        const size_t have = std::min(want, hdr_buf.size() - body_off);
        if (have > 0) std::memcpy(resp.body.data(), hdr_buf.data() + body_off, have);
        size_t got = have;
        bool body_ok = true;
        int body_errno = 0;
        while (got < want) {
            const ssize_t n = ::recv(fd, resp.body.data() + got, want - got, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                body_errno = errno;
                body_ok = false;
                break;
            }
            if (n == 0) {
                body_ok = false;
                break;
            }
            got += static_cast<size_t>(n);
        }
        return_socket(fd, body_ok && !resp.close_conn);
        if (!body_ok) {
            last_err = "recv_body errno=" + std::to_string(body_errno) + " got=" + std::to_string(got) + "/" + std::to_string(want);
            continue;
        }
        record_conn_ok();
        return true;
    }
    resp.err_detail = last_err;
    record_conn_fail();
    return false;
}

void open_or_init_bitmap(StubFile& stub) {
    State& st = state();
    const uint64_t num_blocks = (stub.orig_size + kBlockSize - 1) / kBlockSize;
    stub.num_blocks = num_blocks;
    const size_t bm_bytes = static_cast<size_t>((num_blocks + 7) / 8);
    stub.bitmap.assign(bm_bytes, 0);

    if (!st.cache_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(st.cache_dir, ec);
        char name[32];
        std::snprintf(name, sizeof(name), "%016llx.bm",
                      static_cast<unsigned long long>(fnv1a64(lower_ascii_str(stub.rel))));
        const std::string bm_path = st.cache_dir + "/" + name;
        const int fd = ::open(bm_path.c_str(), O_RDWR | O_CREAT, 0644);
        if (fd >= 0) {
            uint8_t hdr[kBitmapHeaderBytes]{};
            bool reuse = false;
            struct stat sb{};
            if (::fstat(fd, &sb) == 0 &&
                static_cast<uint64_t>(sb.st_size) == kBitmapHeaderBytes + bm_bytes &&
                ::pread(fd, hdr, sizeof(hdr), 0) == static_cast<ssize_t>(sizeof(hdr))) {
                uint64_t orig = 0;
                uint32_t pfx = 0, bsz = 0;
                std::memcpy(&orig, hdr + 8, 8);
                std::memcpy(&pfx, hdr + 16, 4);
                std::memcpy(&bsz, hdr + 20, 4);
                if (std::memcmp(hdr, kBitmapMagic, 8) == 0 &&
                    orig == stub.orig_size && pfx == stub.prefix_len && bsz == static_cast<uint32_t>(kBlockSize)) {
                    reuse = true;
                }
            }
            if (reuse) {
                size_t got = 0;
                while (got < bm_bytes) {
                    const ssize_t n = ::pread(fd, stub.bitmap.data() + got, bm_bytes - got,
                                              static_cast<off_t>(kBitmapHeaderBytes + got));
                    if (n <= 0) break;
                    got += static_cast<size_t>(n);
                }
            } else {
                const uint32_t bsz = static_cast<uint32_t>(kBlockSize);
                std::memcpy(hdr, kBitmapMagic, 8);
                std::memcpy(hdr + 8, &stub.orig_size, 8);
                std::memcpy(hdr + 16, &stub.prefix_len, 4);
                std::memcpy(hdr + 20, &bsz, 4);
                // Mark blocks fully covered by the authentic .rpftoc prefix as present.
                const uint64_t full_prefix_blocks = static_cast<uint64_t>(stub.prefix_len) / kBlockSize;
                for (uint64_t b = 0; b < full_prefix_blocks && b < num_blocks; ++b) {
                    stub.bitmap[static_cast<size_t>(b >> 3)] |= static_cast<uint8_t>(1u << (b & 7));
                }
                (void)::ftruncate(fd, 0);
                (void)::pwrite(fd, hdr, sizeof(hdr), 0);
                size_t put = 0;
                while (put < bm_bytes) {
                    const ssize_t n = ::pwrite(fd, stub.bitmap.data() + put, bm_bytes - put,
                                               static_cast<off_t>(kBitmapHeaderBytes + put));
                    if (n <= 0) break;
                    put += static_cast<size_t>(n);
                }
            }
            stub.bm_fd = fd;
            return;
        }
    }

    const uint64_t full_prefix_blocks = static_cast<uint64_t>(stub.prefix_len) / kBlockSize;
    for (uint64_t b = 0; b < full_prefix_blocks && b < num_blocks; ++b) {
        stub.bitmap[static_cast<size_t>(b >> 3)] |= static_cast<uint8_t>(1u << (b & 7));
    }
}

void register_stub_locked(const std::string& rel, uint64_t orig_size, uint32_t prefix_len) {
    State& st = state();
    if (st.game_dir.empty() || rel.empty() || orig_size == 0) return;
    const std::string lo = lower_ascii_str(rel);
    if (st.by_rel.count(lo)) return;
    const std::string host_path = st.game_dir + "/" + rel;
    struct stat sb{};
    if (::stat(host_path.c_str(), &sb) != 0 || !S_ISREG(sb.st_mode)) return;
    auto* stub = new StubFile;
    stub->rel = rel;
    stub->host_path = host_path;
    stub->orig_size = orig_size;
    stub->prefix_len = prefix_len;
    open_or_init_bitmap(*stub);
    st.by_rel.emplace(lo, stub);
    st.by_inode.emplace(inode_key(sb), stub);
    st.has_stubs.store(true, std::memory_order_release);
}

uint32_t load_tsv_file_locked(const std::string& path) {
    if (path.empty()) return 0;
    std::ifstream in(path);
    if (!in) return 0;
    std::string line;
    uint32_t loaded = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        const std::string rel = line.substr(0, t1);
        const uint64_t orig = static_cast<uint64_t>(std::strtoull(line.c_str() + t1 + 1, nullptr, 10));
        const uint32_t pfx = static_cast<uint32_t>(std::strtoul(line.c_str() + t2 + 1, nullptr, 10));
        register_stub_locked(rel, orig, pfx);
        ++loaded;
    }
    return loaded;
}

void load_stubs_tsv_locked() {
    State& st = state();
    uint32_t loaded = load_tsv_file_locked(st.stubs_tsv);
    if (!st.cache_dir.empty()) {
        loaded += load_tsv_file_locked(st.cache_dir + "/lan_extra_stubs.tsv");
    }
    std::fprintf(stderr, "[lan-range] active url=http://%s:%s%s stubs=%u cache=%s\n",
                 st.host.c_str(), st.port.c_str(), st.base_path.c_str(), loaded, st.cache_dir.c_str());
}

void ensure_init() {
    State& st = state();
    std::call_once(st.init_once, [&]() {
        const char* url = std::getenv("GTA6RT_LAN_URL");
        const char* game_dir = std::getenv("GTA6RT_LAN_GAME_DIR");
        const char* cache_dir = std::getenv("GTA6RT_LAN_CACHE_DIR");
        const char* stubs_tsv = std::getenv("GTA6RT_LAN_STUBS");
        if (!url || !*url || !game_dir || !*game_dir) return;
        if (!parse_http_url(url, st.host, st.port, st.base_path)) {
            std::fprintf(stderr, "[lan-range] invalid GTA6RT_LAN_URL=%s (disabled)\n", url);
            return;
        }
        st.game_dir = game_dir;
        if (cache_dir && *cache_dir) st.cache_dir = cache_dir;
        if (stubs_tsv && *stubs_tsv) st.stubs_tsv = stubs_tsv;
        st.active = true;
        std::lock_guard lock(st.reg_mu);
        load_stubs_tsv_locked();
    });
}

StubFile* stub_for_fd(int fd) {
    if (fd < 0) return nullptr;
    State& st = state();
    if (!st.has_stubs.load(std::memory_order_acquire)) return nullptr;
    if (static_cast<size_t>(fd) < kFastFdCap) {
        return st.fast_fd[fd].load(std::memory_order_acquire);
    }
    std::lock_guard lock(st.reg_mu);
    auto it = st.slow_fd.find(fd);
    return it == st.slow_fd.end() ? nullptr : it->second;
}

bool write_all_pwrite(int fd, const uint8_t* data, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        const ssize_t n = ::pwrite(fd, data + done, len - done, static_cast<off_t>(offset + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

void fetch_blocks(StubFile& stub, uint64_t first_block, uint64_t last_block) {
    uint64_t b = first_block;
    while (b <= last_block) {
        uint64_t run_start = 0;
        uint64_t run_end = 0;
        {
            std::unique_lock lock(stub.mu);
            if (in_backoff()) {
                return;
            }
            while (b <= last_block) {
                if (stub.bit_get(b)) {
                    ++b;
                    continue;
                }
                if (stub.inflight.count(b)) {
                    stub.cv.wait(lock, [&]() { return !stub.inflight.count(b); });
                    if (in_backoff()) return;
                    continue;
                }
                break;
            }
            if (b > last_block) return;
            run_start = b;
            run_end = b;
            stub.inflight.insert(b);
            while (run_end + 1 <= last_block &&
                   (run_end + 1 - run_start) < kMaxCoalesceBlocks &&
                   !stub.bit_get(run_end + 1) &&
                   !stub.inflight.count(run_end + 1)) {
                ++run_end;
                stub.inflight.insert(run_end);
            }
            if (stub.rw_fd < 0) {
                stub.rw_fd = ::open(stub.host_path.c_str(), O_RDWR);
                if (stub.rw_fd < 0) {
                    const int e = errno;
                    for (uint64_t k = run_start; k <= run_end; ++k) stub.inflight.erase(k);
                    stub.cv.notify_all();
                    log_err_limited("open rw failed " + stub.rel + " errno=" + std::to_string(e));
                    return;
                }
            }
        }

        const uint64_t byte_start = std::max<uint64_t>(run_start * kBlockSize, stub.prefix_len);
        const uint64_t byte_end_excl = std::min<uint64_t>((run_end + 1) * kBlockSize, stub.orig_size);
        bool ok = true;
        uint64_t fetched_now = 0;

        if (byte_start < byte_end_excl) {
            const uint64_t want_len = byte_end_excl - byte_start;
            HttpResp resp;
            if (!do_http("GET", stub.rel, true, byte_start, byte_end_excl - 1, resp, false)) {
                ok = false;
                log_err_limited("GET failed " + stub.rel + " [" + std::to_string(byte_start) + "-" +
                                std::to_string(byte_end_excl - 1) + "] (" + resp.err_detail + ")");
            } else if ((resp.status == 206 || (resp.status == 200 && byte_start == 0 && byte_end_excl == stub.orig_size)) &&
                       resp.body.size() == want_len) {
                int rw_fd;
                {
                    std::lock_guard lock(stub.mu);
                    rw_fd = stub.rw_fd;
                }
                if (!write_all_pwrite(rw_fd, resp.body.data(), resp.body.size(), byte_start)) {
                    ok = false;
                    log_err_limited("pwrite failed " + stub.rel + " errno=" + std::to_string(errno));
                } else {
                    fetched_now = want_len;
                }
            } else {
                ok = false;
                log_err_limited("bad HTTP " + std::to_string(resp.status) + " for " + stub.rel +
                                " got=" + std::to_string(resp.body.size()) + " want=" + std::to_string(want_len));
            }
        }

        {
            std::lock_guard lock(stub.mu);
            for (uint64_t k = run_start; k <= run_end; ++k) {
                if (ok) stub.bit_set_locked(k);
                stub.inflight.erase(k);
            }
            if (ok && fetched_now > 0) {
                stub.fetched_bytes += fetched_now;
                if (!stub.logged_first_fetch) {
                    stub.logged_first_fetch = true;
                    std::fprintf(stderr, "[lan-range] first fetch: %s [%llu..%llu] (%llu KiB)\n",
                                 stub.rel.c_str(),
                                 static_cast<unsigned long long>(byte_start),
                                 static_cast<unsigned long long>(byte_end_excl - 1),
                                 static_cast<unsigned long long>(fetched_now >> 10));
                }
            }
            stub.cv.notify_all();
        }
        if (ok && fetched_now > 0) {
            const uint64_t tot = state().total_fetched_bytes.fetch_add(fetched_now, std::memory_order_relaxed) + fetched_now;
            const uint64_t mb = tot >> 24;  // every 16 MiB
            uint64_t prev = state().last_milestone_mb.load(std::memory_order_relaxed);
            if (mb > prev && state().last_milestone_mb.compare_exchange_strong(prev, mb)) {
                std::fprintf(stderr, "[lan-range] cumulative fetched: %llu MiB (last: %s)\n",
                             static_cast<unsigned long long>(tot >> 20), stub.rel.c_str());
            }
        }
        if (!ok) return;
        b = run_end + 1;
    }
}

}  // namespace

bool enabled() {
    ensure_init();
    return state().active;
}

void on_open_fd(int fd, const std::string& host_path) {
    (void)host_path;
    if (fd < 0) return;
    ensure_init();
    State& st = state();
    if (!st.active || !st.has_stubs.load(std::memory_order_acquire)) return;
    struct stat sb{};
    if (::fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode)) return;
    StubFile* stub = nullptr;
    {
        std::lock_guard lock(st.reg_mu);
        auto it = st.by_inode.find(inode_key(sb));
        if (it != st.by_inode.end()) stub = it->second;
        if (static_cast<size_t>(fd) < kFastFdCap) {
            st.fast_fd[fd].store(stub, std::memory_order_release);
        } else if (stub) {
            st.slow_fd[fd] = stub;
        } else {
            st.slow_fd.erase(fd);
        }
    }
}

void on_close_fd(int fd) {
    if (fd < 0) return;
    State& st = state();
    if (!st.active) return;
    if (static_cast<size_t>(fd) < kFastFdCap) {
        st.fast_fd[fd].store(nullptr, std::memory_order_release);
    } else {
        std::lock_guard lock(st.reg_mu);
        st.slow_fd.erase(fd);
    }
}

void ensure_range_fd(int fd, uint64_t offset, size_t bytes) {
    if (bytes == 0 || fd < 0) return;
    const int saved_errno = errno;
    StubFile* stub = stub_for_fd(fd);
    if (!stub || offset >= stub->orig_size) {
        errno = saved_errno;
        return;
    }
    const uint64_t clamped_end = std::min<uint64_t>(stub->orig_size, offset + static_cast<uint64_t>(bytes));
    if (clamped_end <= stub->prefix_len) {
        errno = saved_errno;
        return;
    }
    const uint64_t eff_start = std::max<uint64_t>(offset, stub->prefix_len);
    const uint64_t first_block = eff_start / kBlockSize;
    const uint64_t last_block = (clamped_end - 1) / kBlockSize;
    fetch_blocks(*stub, first_block, last_block);
    errno = saved_errno;
}

bool try_materialize_missing(const std::string& rel, const std::string& game_dir, std::string& out_host_path) {
    ensure_init();
    State& st = state();
    if (!st.active || should_skip_missing_probe(rel)) return false;
    const std::string lo = lower_ascii_str(rel);
    {
        std::unique_lock lock(st.reg_mu);
        st.mat_cv.wait(lock, [&]() { return st.materializing.count(lo) == 0; });
        if (auto m = st.missing_404.find(lo); m != st.missing_404.end()) {
            if (now_ms() < m->second) return false;
            st.missing_404.erase(m);
        }
        auto it = st.by_rel.find(lo);
        if (it != st.by_rel.end()) {
            out_host_path = it->second->host_path;
            return true;
        }
        st.materializing.insert(lo);
    }
    struct MatGuard {
        State& st;
        const std::string& lo;
        ~MatGuard() {
            std::lock_guard lock(st.reg_mu);
            st.materializing.erase(lo);
            st.mat_cv.notify_all();
        }
    } guard{st, lo};

    HttpResp resp;
    if (!do_http("HEAD", rel, false, 0, 0, resp, true)) return false;
    if (resp.status == 404) {
        std::lock_guard lock(st.reg_mu);
        st.missing_404[lo] = now_ms() + kNegativeCacheTtlMs;
        return false;
    }
    if (resp.status != 200 || !resp.has_content_length) return false;
    const uint64_t orig_size = resp.content_length;
    const std::string dst = game_dir + "/" + rel;
    const std::string tmp = dst + ".lanpart";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dst).parent_path(), ec);
    struct stat existing{};
    if (::stat(dst.c_str(), &existing) != 0) {
        int fd = ::open(tmp.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return false;
        if (::ftruncate(fd, static_cast<off_t>(orig_size)) != 0) {
            const int e = errno;
            ::close(fd);
            ::unlink(tmp.c_str());
            log_err_limited("ftruncate missing file failed " + rel + " errno=" + std::to_string(e));
            return false;
        }
        ::close(fd);
        if (::rename(tmp.c_str(), dst.c_str()) != 0) {
            ::unlink(tmp.c_str());
            if (::stat(dst.c_str(), &existing) != 0) return false;
        }
    }
    bool added = false;
    {
        std::lock_guard lock(st.reg_mu);
        if (!st.by_rel.count(lo)) {
            register_stub_locked(rel, orig_size, 0);
            added = st.by_rel.count(lo) > 0;
            if (added && !st.cache_dir.empty()) {
                std::error_code mkec;
                std::filesystem::create_directories(st.cache_dir, mkec);
                std::ofstream out(st.cache_dir + "/lan_extra_stubs.tsv", std::ios::app);
                if (out) out << rel << "\t" << orig_size << "\t0\n";
            }
        }
    }
    if (added) {
        std::fprintf(stderr, "[lan-range] materialized sparse: %s (%llu bytes)\n",
                     rel.c_str(), static_cast<unsigned long long>(orig_size));
    }
    out_host_path = dst;
    return true;
}

}  // namespace rt::lan_range
