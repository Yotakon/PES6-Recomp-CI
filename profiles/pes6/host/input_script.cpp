// Implementacion del guion de entrada (PES6_INPUT_SCRIPT). Ver input_script.hpp.
//
// Decisiones de formato:
//   - Una linea = "<despacho> <botones> <lx> <ly>", con `dispatch` opcional.
//   - `#` inicia comentario (linea completa o al final).
//   - Numeros en base 0: 0x... hex, 0... octal no se usa, resto decimal.
//   - `hold`/`release` no existen: el evento se mantiene hasta el siguiente.
//   - Los eventos se ordenan por despacho (orden estable: gana la ultima linea
//     para despachos repetidos).
//   - Un fichero invalido o vacio no deja guion a medias: se descarta entero.

#include "input_script.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct Event {
    std::uint64_t dispatch = 0;
    std::uint32_t buttons = 0;
    std::uint8_t lx = 128;
    std::uint8_t ly = 128;
};

struct State {
    std::vector<Event> events;
    bool loaded = false;
    std::uint64_t last_dispatch = 0;
    int active = -1;
};

// Unico estado; no se exporta fuera de esta unidad.
State g_state;

const std::uint8_t kCenter = 128;

char *trim(char *s) {
    while (*s != '\0' && std::isspace(static_cast<unsigned char>(*s)) != 0) {
        ++s;
    }
    char *end = s + std::strlen(s);
    while (end > s && std::isspace(static_cast<unsigned char>(end[-1])) != 0) {
        --end;
    }
    *end = '\0';
    return s;
}

// Siguiente token separado por espacios o tabuladores; avanza *cursor.
char *next_token(char **cursor) {
    if (cursor == nullptr || *cursor == nullptr) {
        return nullptr;
    }
    char *p = *cursor;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p == '\0') {
        *cursor = p;
        return nullptr;
    }
    char *start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        ++p;
    }
    if (*p != '\0') {
        *p = '\0';
        ++p;
    }
    *cursor = p;
    return start;
}

// Parsea un entero no negativo en base 0 y exige que no sobre nada.
bool parse_u64(const char *text, std::uint64_t *out) {
    if (text == nullptr || *text == '\0' || *text == '-') {
        return false;
    }
    errno = 0;
    char *end = nullptr;
    const unsigned long long value = std::strtoull(text, &end, 0);
    if (errno == ERANGE || end == text || (end != nullptr && *end != '\0')) {
        return false;
    }
    *out = static_cast<std::uint64_t>(value);
    return true;
}

void report(const char *path, std::size_t line, const char *why) {
    std::fprintf(stderr, "[input] guion %s:%zu: %s\n", path ? path : "(null)",
                 line, why);
}

// 1 = evento valido; 0 = linea vacia; <0 = error ya reportado por el llamante.
int parse_line(char *line, Event *out) {
    char *cursor = line;
    const char *hash = std::strchr(cursor, '#');
    if (hash != nullptr) {
        cursor[hash - cursor] = '\0';
    }
    cursor = trim(cursor);
    if (*cursor == '\0') {
        return 0;
    }

    char *rest = cursor;
    char *token = next_token(&rest);
    if (token == nullptr) {
        return 0;
    }

    // `dispatch` opcional (case-insensitive) delante del despacho.
    if (std::isalpha(static_cast<unsigned char>(token[0])) != 0) {
        char lower[16];
        std::size_t n = std::strlen(token);
        if (n >= sizeof(lower)) {
            return -1;
        }
        for (std::size_t i = 0; i < n; ++i) {
            lower[i] = static_cast<char>(
                std::tolower(static_cast<unsigned char>(token[i])));
        }
        lower[n] = '\0';
        if (std::strcmp(lower, "dispatch") != 0) {
            return -1;
        }
        token = next_token(&rest);
        if (token == nullptr) {
            return -1;
        }
    }

    std::uint64_t fields[4];
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            token = next_token(&rest);
        }
        if (token == nullptr || !parse_u64(token, &fields[i])) {
            return -1;
        }
    }
    if (next_token(&rest) != nullptr) {
        return -1;  // tokens de mas: guion ambiguo, mejor fallar.
    }
    if (fields[1] > 0xFFFFu) {
        return -1;
    }
    if (fields[2] > 255u || fields[3] > 255u) {
        return -1;
    }

    out->dispatch = fields[0];
    out->buttons = static_cast<std::uint32_t>(fields[1]);
    out->lx = static_cast<std::uint8_t>(fields[2]);
    out->ly = static_cast<std::uint8_t>(fields[3]);
    return 1;
}

}  // namespace

extern "C" bool pes6_input_load(const char *path) {
    pes6_input_reset();
    if (path == nullptr || *path == '\0') {
        return false;
    }

    std::ifstream file(path);
    if (!file) {
        std::fprintf(stderr, "[input] guion %s: no se puede abrir\n", path);
        return false;
    }

    std::vector<Event> events;
    std::string text;
    std::size_t number = 0;
    while (std::getline(file, text)) {
        ++number;
        if (!text.empty() && text.back() == '\r') {
            text.pop_back();
        }
        std::vector<char> buffer(text.begin(), text.end());
        buffer.push_back('\0');

        Event event;
        const int parsed = parse_line(buffer.data(), &event);
        if (parsed < 0) {
            report(path, number, "linea invalida (se espera <despacho> <botones> <lx> <ly>)");
            return false;
        }
        if (parsed > 0) {
            events.push_back(event);
        }
    }

    if (events.empty()) {
        report(path, 0, "sin eventos");
        return false;
    }

    std::stable_sort(events.begin(), events.end(),
                     [](const Event &a, const Event &b) {
                         return a.dispatch < b.dispatch;
                     });

    g_state.events = std::move(events);
    g_state.loaded = true;
    g_state.last_dispatch = 0;
    g_state.active = -1;
    return true;
}

extern "C" void pes6_input_apply(std::uint64_t dispatch, std::uint32_t *buttons,
                                 std::uint8_t *lx, std::uint8_t *ly) {
    std::uint32_t value_buttons = 0;
    std::uint8_t value_lx = kCenter;
    std::uint8_t value_ly = kCenter;

    if (g_state.loaded) {
        const auto it = std::upper_bound(
            g_state.events.begin(), g_state.events.end(), dispatch,
            [](std::uint64_t value, const Event &event) {
                return value < event.dispatch;
            });
        if (it != g_state.events.begin()) {
            const std::size_t index =
                static_cast<std::size_t>((it - 1) - g_state.events.begin());
            const Event &event = g_state.events[index];
            value_buttons = event.buttons;
            value_lx = event.lx;
            value_ly = event.ly;
            g_state.active = static_cast<int>(index);
        } else {
            g_state.active = -1;
        }
        g_state.last_dispatch = dispatch;
    }

    if (buttons != nullptr) {
        *buttons = value_buttons;
    }
    if (lx != nullptr) {
        *lx = value_lx;
    }
    if (ly != nullptr) {
        *ly = value_ly;
    }
}

extern "C" void pes6_input_reset() {
    g_state.events.clear();
    g_state.loaded = false;
    g_state.last_dispatch = 0;
    g_state.active = -1;
}

extern "C" bool pes6_input_loaded() { return g_state.loaded; }

extern "C" std::size_t pes6_input_event_count() { return g_state.events.size(); }

extern "C" int pes6_input_active_index() { return g_state.active; }
