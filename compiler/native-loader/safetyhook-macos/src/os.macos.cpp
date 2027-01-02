#include <dlfcn.h>
#include <mach/mach.h>
#include <sys/mman.h>
#include <unistd.h>

#include "safetyhook/common.hpp"
#include "safetyhook/utility.hpp"

#include "safetyhook/os.hpp"

extern "C" kern_return_t mach_vm_protect(vm_map_t task, mach_vm_address_t address, mach_vm_size_t size, boolean_t setMaximum,
                                         vm_prot_t protection);
extern "C" kern_return_t mach_vm_region(vm_map_read_t task, mach_vm_address_t* address, mach_vm_size_t* size,
                                        vm_region_flavor_t flavor, vm_region_info_t info, mach_msg_type_number_t* count,
                                        mach_port_t* object);

namespace safetyhook {
namespace {
vm_prot_t ToProtection(VmAccess access) {
    return (access.read ? VM_PROT_READ : 0) | (access.write ? VM_PROT_WRITE : 0) | (access.execute ? VM_PROT_EXECUTE : 0);
}
} // namespace

std::expected<uint8_t*, OsError> vm_allocate(uint8_t* address, size_t size, VmAccess access) {
    void* const result = mmap(address, size, ToProtection(access), MAP_PRIVATE | MAP_ANON, -1, 0);
    if (result == MAP_FAILED)
        return std::unexpected{OsError::FAILED_TO_ALLOCATE};
    return static_cast<uint8_t*>(result);
}

void vm_free(uint8_t* address) {
    munmap(address, system_info().allocation_granularity);
}

std::expected<uint32_t, OsError> vm_protect(uint8_t* address, size_t size, VmAccess access) {
    return vm_protect(address, size, static_cast<uint32_t>(ToProtection(access)));
}

std::expected<uint32_t, OsError> vm_protect(uint8_t* address, size_t size, uint32_t protect) {
    const auto region = vm_query(address);
    if (!region || region->is_free)
        return std::unexpected{OsError::FAILED_TO_PROTECT};
    const size_t page = system_info().page_size;
    const auto start = align_down(reinterpret_cast<uintptr_t>(address), page);
    const auto end = align_up(reinterpret_cast<uintptr_t>(address) + size, page);
    const auto wanted = static_cast<vm_prot_t>(protect);
    const auto set = [&](vm_prot_t protection) {
        return mach_vm_protect(mach_task_self(), start, end - start, FALSE, protection) == KERN_SUCCESS;
    };
    if (!set(wanted) && !set(wanted | VM_PROT_COPY))
        return std::unexpected{OsError::FAILED_TO_PROTECT};
    return static_cast<uint32_t>(ToProtection(region->access));
}

std::expected<VmBasicInfo, OsError> vm_query(uint8_t* address) {
    const auto wanted = reinterpret_cast<mach_vm_address_t>(address);
    mach_vm_address_t start = wanted;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), &start, &size, VM_REGION_BASIC_INFO_64, reinterpret_cast<vm_region_info_t>(&info),
                       &count, &object) != KERN_SUCCESS)
        return std::unexpected{OsError::FAILED_TO_QUERY};
    if (start > wanted)
        return VmBasicInfo{address, static_cast<size_t>(start - wanted), VmAccess{}, true};
    const VmAccess access{(info.protection & VM_PROT_READ) != 0, (info.protection & VM_PROT_WRITE) != 0,
                          (info.protection & VM_PROT_EXECUTE) != 0};
    return VmBasicInfo{reinterpret_cast<uint8_t*>(start), static_cast<size_t>(size), access, false};
}

bool vm_is_readable(uint8_t* address, size_t) {
    return vm_query(address).value_or(VmBasicInfo{}).access.read;
}

bool vm_is_writable(uint8_t* address, size_t) {
    return vm_query(address).value_or(VmBasicInfo{}).access.write;
}

bool vm_is_executable(uint8_t* address) {
    return vm_query(address).value_or(VmBasicInfo{}).access.execute;
}

SystemInfo system_info() {
    const auto page = static_cast<uint32_t>(sysconf(_SC_PAGESIZE));
    return {page, page, reinterpret_cast<uint8_t*>(0x100000000), reinterpret_cast<uint8_t*>(1ull << 47)};
}

// Rosetta reports the JIT memory of a game as read-only. It must stay writable, or the next method the JIT compiles crashes.
void trap_threads(uint8_t* from, uint8_t* to, size_t len, const std::function<void()>& run_fn) {
    const auto unlock = [&](uint8_t* code) { return vm_protect(code, len, VM_ACCESS_RWX).has_value(); };
    const auto lock = [&](uint8_t* code) {
        Dl_info library{};
        if (dladdr(code, &library) != 0)
            vm_protect(code, len, VM_ACCESS_RX);
    };
    if (!unlock(from) || !unlock(to))
        return;
    run_fn();
    lock(to);
    lock(from);
}

void fix_ip(ThreadContext, uint8_t*, uint8_t*) {
}
} // namespace safetyhook
