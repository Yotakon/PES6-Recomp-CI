#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#include "compat.h"

// Local adaptation for the PES 6 port.
//
// PPSSPP's copy routes av_log() through Common/Log.h, which is not vendored.
// The decoder only calls it for malformed frames and diagnostics, so print to
// stderr and stay quiet unless PES6_ATRAC_LOG asks for N messages. The
// signature and the call sites in the decoder are unchanged.
namespace {

int &log_budget() {
    static int budget = -1;
    if (budget < 0) {
        const char *env = std::getenv("PES6_ATRAC_LOG");
        budget = env != nullptr ? std::atoi(env) : 0;
    }
    return budget;
}

}  // namespace

void av_log(int level, const char *fmt, ...) {
    (void)level;
    int &budget = log_budget();
    if (budget <= 0) return;
    --budget;

    va_list args;
    va_start(args, fmt);
    std::fputs("[at3] ", stderr);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
    va_end(args);
}
