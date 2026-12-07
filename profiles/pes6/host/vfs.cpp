#include "vfs.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <vector>

namespace psprecomp {
namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kBlock = 0x800u;

std::uint64_t align_up(std::uint64_t v, std::uint64_t a) { return (v + a - 1u) / a * a; }

struct Segment {
    std::uint64_t vstart = 0;
    std::uint64_t len = 0;                    // longitud virtual
    int source = 0;                           // 0 = memoria, 1 = fichero
    std::shared_ptr<std::vector<std::uint8_t>> mem;
    std::string path;                         // source == 1
    std::uint64_t file_off = 0;
    std::uint64_t file_len = 0;               // bytes reales; el resto es 0
};

struct VirtualFile {
    std::vector<Segment> segments;            // ordenados por vstart
    std::uint64_t size = 0;
    std::uint64_t pos = 0;
    std::map<std::string, int> fds;           // cache de descriptores

    ~VirtualFile() {
        for (auto &kv : fds) {
            if (kv.second >= 0) ::close(kv.second);
        }
    }

    int fd_for(const std::string &path) {
        const auto it = fds.find(path);
        if (it != fds.end()) return it->second;
        const int fd = ::open(path.c_str(), O_RDONLY);
        fds[path] = fd;
        return fd;
    }

    const Segment *find(std::uint64_t at) const {
        std::size_t lo = 0, hi = segments.size();
        while (lo < hi) {
            const std::size_t mid = (lo + hi) / 2;
            if (segments[mid].vstart + segments[mid].len <= at) lo = mid + 1;
            else hi = mid;
        }
        return lo < segments.size() && segments[lo].vstart <= at ? &segments[lo] : nullptr;
    }

    ssize_t read(char *buf, std::size_t n) {
        std::size_t done = 0;
        while (done < n && pos < size) {
            const Segment *s = find(pos);
            if (!s) break;
            const std::uint64_t in_seg = pos - s->vstart;
            const std::size_t chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(n - done, s->len - in_seg));
            if (s->source == 0) {
                std::memcpy(buf + done, s->mem->data() + in_seg, chunk);
            } else {
                // Parte real del fichero + relleno de ceros hasta `len`.
                std::size_t copied = 0;
                if (in_seg < s->file_len) {
                    const std::size_t real = static_cast<std::size_t>(
                        std::min<std::uint64_t>(chunk, s->file_len - in_seg));
                    const int fd = fd_for(s->path);
                    if (fd < 0) return -1;
                    while (copied < real) {
                        const ssize_t r = ::pread(fd, buf + done + copied, real - copied,
                                                  static_cast<off_t>(s->file_off + in_seg + copied));
                        if (r <= 0) return -1;
                        copied += static_cast<std::size_t>(r);
                    }
                }
                if (copied < chunk) std::memset(buf + done + copied, 0, chunk - copied);
            }
            done += chunk;
            pos += chunk;
        }
        return static_cast<ssize_t>(done);
    }
};

ssize_t cookie_read(void *c, char *buf, std::size_t n) {
    return static_cast<VirtualFile *>(c)->read(buf, n);
}
ssize_t cookie_write(void *, const char *, std::size_t) { return -1; }
int cookie_seek(void *c, off64_t *offset, int whence) {
    auto *v = static_cast<VirtualFile *>(c);
    std::int64_t base = 0;
    if (whence == SEEK_CUR) base = static_cast<std::int64_t>(v->pos);
    else if (whence == SEEK_END) base = static_cast<std::int64_t>(v->size);
    else if (whence != SEEK_SET) return -1;
    const std::int64_t target = base + *offset;
    if (target < 0) return -1;
    v->pos = static_cast<std::uint64_t>(target);
    *offset = target;
    return 0;
}
int cookie_close(void *c) {
    delete static_cast<VirtualFile *>(c);
    return 0;
}

struct Replacement {
    std::size_t index;
    std::string path;
    std::uint64_t size;
};

bool parse_index(const std::string &name, std::size_t &out) {
    std::size_t i = 0;
    std::size_t v = 0;
    while (i < name.size() && std::isdigit(static_cast<unsigned char>(name[i]))) {
        v = v * 10u + static_cast<std::size_t>(name[i] - '0');
        ++i;
    }
    if (i == 0) return false;
    if (i < name.size() && name[i] != '.') return false;
    out = v;
    return true;
}

// Reemplazos aplicables a `stem`, ya resueltos por orden de mods (el ultimo
// gana).
std::map<std::size_t, Replacement> collect_replacements(const fs::path &root,
                                                        const std::string &stem) {
    std::map<std::size_t, Replacement> out;
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return out;
    std::vector<std::string> mods;
    for (const auto &e : fs::directory_iterator(root, ec)) {
        if (!e.is_directory(ec)) continue;
        const std::string name = e.path().filename().string();
        if (name.empty() || name[0] == '.' || name[0] == '_') continue;
        if (fs::exists(e.path() / "disabled", ec)) continue;
        mods.push_back(name);
    }
    std::sort(mods.begin(), mods.end());
    for (const auto &mod : mods) {
        const fs::path dir = root / mod / "afs" / stem;
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto &f : fs::directory_iterator(dir, ec)) {
            if (!f.is_regular_file(ec)) continue;
            std::size_t idx = 0;
            if (!parse_index(f.path().filename().string(), idx)) continue;
            const std::uint64_t sz = f.file_size(ec);
            if (ec || sz == 0) continue;
            out[idx] = Replacement{idx, f.path().string(), sz};
        }
    }
    return out;
}

std::string stem_of(const std::string &host_path) {
    std::string name = fs::path(host_path).filename().string();
    std::string lower;
    for (char c : name) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (lower.size() < 5 || lower.compare(lower.size() - 4, 4, ".afs") != 0) return {};
    return lower.substr(0, lower.size() - 4);
}

}  // namespace

std::string vfs_mods_root() {
    if (const char *e = std::getenv("PES6_MODS")) {
        if (*e) return e;
    }
    return "mods";
}

std::FILE *vfs_open_with_root(const std::string &host_path, const std::string &mods_root,
                              std::size_t *replaced) {
    if (replaced) *replaced = 0;
    const std::string stem = stem_of(host_path);
    // over.afs queda fuera: el AOT de overlays corresponde a los modulos reales.
    const bool eligible = !stem.empty() && stem.find("over") == std::string::npos;
    std::map<std::size_t, Replacement> repl;
    if (eligible) repl = collect_replacements(mods_root, stem);
    if (repl.empty()) return std::fopen(host_path.c_str(), "rb");

    const int base_fd = ::open(host_path.c_str(), O_RDONLY);
    if (base_fd < 0) return nullptr;
    struct stat st {};
    if (::fstat(base_fd, &st) != 0 || st.st_size < static_cast<off_t>(kBlock)) {
        ::close(base_fd);
        return std::fopen(host_path.c_str(), "rb");
    }
    const std::uint64_t orig_size = static_cast<std::uint64_t>(st.st_size);

    // Tabla: tamanio = primer bloque de inicio * 0x800.
    std::uint32_t first_pair[2] = {0, 0};
    if (::pread(base_fd, first_pair, 8, 0) != 8 || first_pair[0] == 0 ||
        first_pair[0] > 0x1000u || std::uint64_t(first_pair[0]) * kBlock > orig_size) {
        ::close(base_fd);
        std::fprintf(stderr, "[vfs] %s: tabla de bloques invalida; sin mods\n", host_path.c_str());
        return std::fopen(host_path.c_str(), "rb");
    }
    const std::uint64_t table_bytes = std::uint64_t(first_pair[0]) * kBlock;
    auto table = std::make_shared<std::vector<std::uint8_t>>(table_bytes);
    if (::pread(base_fd, table->data(), table->size(), 0) !=
        static_cast<ssize_t>(table->size())) {
        ::close(base_fd);
        return std::fopen(host_path.c_str(), "rb");
    }
    ::close(base_fd);

    std::size_t count = 0;
    while ((count + 1) * 8 <= table->size()) {
        std::uint32_t pair[2];
        std::memcpy(pair, table->data() + count * 8, 8);
        if (pair[0] == 0 && pair[1] == 0) break;
        ++count;
    }

    auto *vf = new VirtualFile();
    {
        Segment s;
        s.vstart = 0;
        s.len = table_bytes;
        s.source = 0;
        s.mem = table;  // se parchea mas abajo (mismo buffer compartido)
        vf->segments.push_back(s);
    }
    {
        Segment s;
        s.vstart = table_bytes;
        s.len = orig_size - table_bytes;
        s.source = 1;
        s.path = host_path;
        s.file_off = table_bytes;
        s.file_len = orig_size - table_bytes;
        vf->segments.push_back(s);
    }

    std::uint64_t cursor = align_up(orig_size, kBlock);
    std::size_t applied = 0;
    for (const auto &kv : repl) {
        const Replacement &r = kv.second;
        if (r.index >= count) {
            std::fprintf(stderr, "[vfs] %s: entrada %zu fuera de la tabla (%zu); ignorada\n",
                         stem.c_str(), r.index, count);
            continue;
        }
        const std::uint64_t blocks = align_up(r.size, kBlock) / kBlock;
        // Si hay hueco entre el final original y `cursor`, se rellena de ceros.
        std::uint64_t prev_end = vf->segments.back().vstart + vf->segments.back().len;
        if (cursor > prev_end) {
            Segment pad;
            pad.vstart = prev_end;
            pad.len = cursor - prev_end;
            pad.source = 1;
            pad.path = host_path;
            pad.file_len = 0;
            vf->segments.push_back(pad);
        }
        Segment s;
        s.vstart = cursor;
        s.len = blocks * kBlock;
        s.source = 1;
        s.path = r.path;
        s.file_off = 0;
        s.file_len = r.size;
        vf->segments.push_back(s);
        const std::uint32_t pair[2] = {static_cast<std::uint32_t>(cursor / kBlock),
                                       static_cast<std::uint32_t>(blocks)};
        std::memcpy(table->data() + r.index * 8, pair, 8);
        cursor += blocks * kBlock;
        ++applied;
        std::fprintf(stderr, "[vfs] %s[%zu] <- %s (%llu B, %llu bloques)\n", stem.c_str(),
                     r.index, r.path.c_str(), static_cast<unsigned long long>(r.size),
                     static_cast<unsigned long long>(blocks));
    }
    if (applied == 0) {
        delete vf;
        return std::fopen(host_path.c_str(), "rb");
    }
    vf->size = vf->segments.back().vstart + vf->segments.back().len;
    if (replaced) *replaced = applied;

    cookie_io_functions_t fn{};
    fn.read = cookie_read;
    fn.write = cookie_write;
    fn.seek = cookie_seek;
    fn.close = cookie_close;
    std::FILE *f = fopencookie(vf, "rb", fn);
    if (!f) {
        delete vf;
        return std::fopen(host_path.c_str(), "rb");
    }
    std::setvbuf(f, nullptr, _IONBF, 0);
    std::fprintf(stderr, "[vfs] %s: %zu entradas sustituidas, tamanio virtual %llu B\n",
                 stem.c_str(), applied, static_cast<unsigned long long>(vf->size));
    return f;
}

std::FILE *vfs_open_readonly(const std::string &host_path) {
    return vfs_open_with_root(host_path, vfs_mods_root(), nullptr);
}

}  // namespace psprecomp
