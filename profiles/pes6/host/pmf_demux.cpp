#include "pmf_demux.hpp"

#include <cstdio>
#include <cstring>
#include <utility>

namespace psprecomp {
namespace {

std::uint32_t be32(const std::uint8_t *p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}

std::int64_t read_ts(const std::uint8_t *p) {
    // 33 bits repartidos en 5 bytes con bits marcador.
    return (std::int64_t(p[0] & 0x0E) << 29) | (std::int64_t(p[1]) << 22) |
           (std::int64_t(p[2] & 0xFE) << 14) | (std::int64_t(p[3]) << 7) |
           (std::int64_t(p[4]) >> 1);
}

// Recoge SPS (7) y PPS (8) del primer AU que los traiga.
void harvest_parameter_sets(PmfVideo &v, const PmfAu &au) {
    const std::uint8_t *d = v.es.data() + au.offset;
    const std::size_t n = au.size;
    std::size_t i = 0;
    while (i + 4 <= n) {
        std::size_t sc = 0;
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) sc = 3;
        else if (i + 4 < n && d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 0 && d[i + 3] == 1) sc = 4;
        if (sc == 0) { ++i; continue; }
        const std::size_t nal = i + sc;
        std::size_t end = nal + 1;
        while (end + 3 <= n &&
               !(d[end] == 0 && d[end + 1] == 0 && (d[end + 2] == 1 ||
                 (d[end + 2] == 0 && end + 3 < n && d[end + 3] == 1)))) {
            ++end;
        }
        if (end + 3 > n) end = n;
        const int type = d[nal] & 0x1F;
        if ((type == 7 && v.sps.empty()) || (type == 8 && v.pps.empty())) {
            std::vector<std::uint8_t> nalu = {0, 0, 0, 1};
            nalu.insert(nalu.end(), d + nal, d + end);
            (type == 7 ? v.sps : v.pps) = std::move(nalu);
        }
        i = end;
    }
}


using MarkList = std::vector<std::pair<std::size_t, std::pair<std::int64_t, std::int64_t>>>;

// Divide el ES Annex-B en access units: un AU nuevo empieza con un AUD, con
// SPS/PPS/SEI tras un slice, o con un slice con first_mb_in_slice == 0 tras
// otro slice. El PTS sale de las marcas de los PES (si un AU empieza justo en
// una) o se interpola con 3003 ticks (29,97 fps) desde el AU anterior.
void split_access_units(PmfVideo &v, const MarkList &marks) {
    const std::uint8_t *d = v.es.data();
    const std::size_t n = v.es.size();
    std::vector<std::size_t> starts;
    bool seen_vcl = false;
    std::size_t i = 0;
    while (i + 4 <= n) {
        std::size_t sc = 0;
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) sc = 3;
        else if (i + 4 < n && d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 0 && d[i + 3] == 1) sc = 4;
        if (sc == 0) { ++i; continue; }
        const std::size_t nal = i + sc;
        if (nal >= n) break;
        const int type = d[nal] & 0x1F;
        bool begins = false;
        if (type == 9 || type == 7 || type == 8 || type == 6) {
            begins = seen_vcl;
            if (begins) seen_vcl = false;
        } else if (type == 1 || type == 5) {
            if (nal + 1 < n && (d[nal + 1] & 0x80) && seen_vcl) begins = true;
            seen_vcl = true;
        }
        if (begins || starts.empty()) starts.push_back(i);
        i = nal + 1;
    }
    std::size_t mi = 0;
    std::int64_t prev_pts = -1, prev_dts = -1;
    for (std::size_t k = 0; k < starts.size(); ++k) {
        PmfAu au;
        au.offset = starts[k];
        au.size = (k + 1 < starts.size() ? starts[k + 1] : n) - starts[k];
        while (mi < marks.size() && marks[mi].first < au.offset) ++mi;
        if (mi < marks.size() && marks[mi].first <= au.offset + 4) {
            au.pts = marks[mi].second.first;
            au.dts = marks[mi].second.second;
        } else {
            au.pts = prev_pts >= 0 ? prev_pts + 3003 : 0;
            au.dts = prev_dts >= 0 ? prev_dts + 3003 : -1;
        }
        prev_pts = au.pts;
        prev_dts = au.dts;
        v.aus.push_back(au);
    }
}

// AU de audio: 0F D0 xx yy 00 00 00 00 + bloque; el tamano del bloque sale de
// la cabecera: ((xx & 3) << 8 | yy) * 8 + 8 (744 B en PES 6, stride 752 B).
void split_atrac_blocks(PmfVideo &v, const std::vector<std::uint8_t> &es) {
    std::size_t pos = 0;
    while (pos + 8 <= es.size()) {
        if (es[pos] != 0x0F || es[pos + 1] != 0xD0) break;
        const std::uint32_t size =
            (((std::uint32_t(es[pos + 2]) & 3u) << 8) | es[pos + 3]) * 8u + 8u;
        if (v.atrac_block_size == 0) v.atrac_block_size = size;
        if (size != v.atrac_block_size || pos + 8 + size > es.size()) break;
        v.atrac_blocks.insert(v.atrac_blocks.end(), es.begin() + pos + 8,
                              es.begin() + pos + 8 + size);
        ++v.atrac_block_count;
        pos += 8 + size;
    }
}

}  // namespace

bool pmf_demux_memory(const std::uint8_t *data, std::size_t size, PmfVideo &out,
                      std::string &error) {
    out = PmfVideo{};
    if (size < 0x900 || std::memcmp(data, "PSMF", 4) != 0) {
        error = "no es un PSMF";
        return false;
    }
    std::size_t pos = be32(data + 8);  // offset del MPEG-PS (0x800)
    if (pos < 0x100 || pos >= size) pos = 0x800;

    // Dimensiones: entradas de stream de 16 B desde 0x82; width/16 y height/16
    // en los bytes 12 y 13 de la entrada de video.
    for (std::size_t e = 0x82; e + 16 <= 0x800 && e < 0x82 + 16 * 16; e += 16) {
        if ((data[e] & 0xF0) == 0xE0 && data[e + 12] && data[e + 13]) {
            out.width = std::uint32_t(data[e + 12]) * 16u;
            out.height = std::uint32_t(data[e + 13]) * 16u;
            break;
        }
    }

    std::vector<std::uint8_t> audio_es;  // payloads 0xBD sin el prefijo de 4 B
    struct Mark { std::size_t offset; std::int64_t pts; std::int64_t dts; };
    std::vector<Mark> marks;

    while (pos + 4 <= size) {
        if (!(data[pos] == 0 && data[pos + 1] == 0 && data[pos + 2] == 1)) {
            ++pos;
            continue;
        }
        const std::uint8_t id = data[pos + 3];
        if (id == 0xBA) {  // pack header (MPEG-2)
            if (pos + 14 > size) break;
            pos += 14 + (data[pos + 13] & 7u);
            continue;
        }
        if (id == 0xB9) break;  // fin de programa
        if (id < 0xBB) { pos += 4; continue; }
        if (pos + 6 > size) break;
        const std::size_t len = (std::size_t(data[pos + 4]) << 8) | data[pos + 5];
        const std::size_t next = pos + 6 + len;
        if (next > size) break;
        if (id == 0xBD && len >= 3) {
            // Private stream 1: PES + prefijo de 4 B (puntero al primer AU) y
            // los AU ATRAC3+ (cabecera de 8 B + bloque) repartidos en paquetes.
            const std::uint8_t *h = data + pos + 6;
            const std::size_t hlen = h[2];
            if (3 + hlen + 4 <= len) {
                const std::uint8_t *payload = h + 3 + hlen + 4;
                const std::size_t plen = len - 3 - hlen - 4;
                audio_es.insert(audio_es.end(), payload, payload + plen);
            }
        }
        if (id >= 0xE0 && id <= 0xEF && len >= 3) {
            const std::uint8_t *h = data + pos + 6;
            const std::uint8_t flags = h[1];
            const std::size_t hlen = h[2];
            if (3 + hlen <= len) {
                std::int64_t pts = -1, dts = -1;
                if ((flags & 0x80) && hlen >= 5) pts = read_ts(h + 3);
                if ((flags & 0x40) && hlen >= 10) dts = read_ts(h + 8);
                const std::uint8_t *payload = h + 3 + hlen;
                const std::size_t plen = len - 3 - hlen;
                if (pts >= 0) marks.push_back({out.es.size(), pts, dts});
                out.es.insert(out.es.end(), payload, payload + plen);
            }
        }
        pos = next;
    }
    split_access_units(out, marks.empty() ? std::vector<std::pair<std::size_t, std::pair<std::int64_t, std::int64_t>>>{}
                                         : [&] {
        std::vector<std::pair<std::size_t, std::pair<std::int64_t, std::int64_t>>> m;
        for (const auto &k : marks) m.push_back({k.offset, {k.pts, k.dts}});
        return m;
    }());

    split_atrac_blocks(out, audio_es);

    if (out.aus.empty()) {
        error = "sin video en el PSMF";
        return false;
    }
    for (const auto &au : out.aus) {
        harvest_parameter_sets(out, au);
        if (!out.sps.empty() && !out.pps.empty()) break;
    }
    return true;
}

bool pmf_demux_file(const std::string &path, PmfVideo &out, std::string &error) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) {
        error = "no se puede abrir " + path;
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n <= 0) {
        std::fclose(f);
        error = "fichero vacio";
        return false;
    }
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(n));
    const std::size_t got = std::fread(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    if (got != buf.size()) {
        error = "lectura incompleta";
        return false;
    }
    return pmf_demux_memory(buf.data(), buf.size(), out, error);
}

}  // namespace psprecomp
