#define trap_threads trap_threads_restoring
#include "../../external/safetyhook/src/os.linux.cpp"
#undef trap_threads

#include <dlfcn.h>

namespace safetyhook {
// FEX reports the JIT memory of a game as read-only. It must stay writable, or the next method the JIT compiles crashes.
void trap_threads(uint8_t* from, uint8_t* to, size_t len, const std::function<void()>& run_fn) {
    const auto page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    const auto protect = [&](uint8_t* code, int protection) {
        auto* const start = align_down(code, page);
        return mprotect(start, static_cast<size_t>(align_up(code + len, page) - start), protection) == 0;
    };
    const auto lock = [&](uint8_t* code) {
        Dl_info library{};
        if (dladdr(code, &library) != 0)
            protect(code, PROT_READ | PROT_EXEC);
    };
    if (!protect(from, PROT_READ | PROT_WRITE | PROT_EXEC) || !protect(to, PROT_READ | PROT_WRITE | PROT_EXEC))
        return;
    run_fn();
    lock(to);
    lock(from);
}
} // namespace safetyhook
