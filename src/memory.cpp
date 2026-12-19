#include "memory.hpp"

#include <cstring>
#include <limits>
#include <vector>

namespace burnout::mem {

namespace {

constexpr DWORD kScarlettImageSize = 0x0B06D000u;
constexpr DWORD kScarlettTimestamp = 0x6AF783D4u;
constexpr uintptr_t kMaxUserAddress = 0x00007FFFFFFEFFFFull;

constexpr DWORD kReadMask =
    PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
    PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

constexpr DWORD kWriteMask =
    PAGE_READWRITE | PAGE_WRITECOPY |
    PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

bool seh_memcpy(void* dst, const void* src, size_t len) noexcept {
    __try {
        std::memcpy(dst, src, len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool check_pe_scarlett(uintptr_t base, size_t region_size, ImageInfo& out) noexcept {
    if (region_size < sizeof(IMAGE_DOS_HEADER)) return false;

    uint8_t mz[2]{};
    if (!seh_memcpy(mz, reinterpret_cast<const void*>(base), 2)) return false;
    if (mz[0] != 'M' || mz[1] != 'Z') return false;

    IMAGE_DOS_HEADER dos{};
    if (!seh_memcpy(&dos, reinterpret_cast<const void*>(base), sizeof(dos))) return false;
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 || dos.e_lfanew > 0x1000) return false;

    const size_t nt_off = static_cast<size_t>(dos.e_lfanew);
    if (nt_off + sizeof(IMAGE_NT_HEADERS64) > region_size) return false;

    IMAGE_NT_HEADERS64 nt{};
    if (!seh_memcpy(&nt, reinterpret_cast<const void*>(base + nt_off), sizeof(nt))) return false;

    if (nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.OptionalHeader.SizeOfImage != kScarlettImageSize ||
        nt.FileHeader.TimeDateStamp != kScarlettTimestamp) {
        return false;
    }

    out = {};
    out.base = base;
    out.size = nt.OptionalHeader.SizeOfImage;
    out.timestamp = nt.FileHeader.TimeDateStamp;

    // Locate .text section (first executable section).
    const size_t sec_off = nt_off + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) + nt.FileHeader.SizeOfOptionalHeader;
    const WORD num_sec = nt.FileHeader.NumberOfSections;
    if (sec_off + static_cast<size_t>(num_sec) * sizeof(IMAGE_SECTION_HEADER) <= region_size) {
        for (WORD i = 0; i < num_sec; ++i) {
            IMAGE_SECTION_HEADER sh{};
            if (!seh_memcpy(&sh, reinterpret_cast<const void*>(base + sec_off + i * sizeof(IMAGE_SECTION_HEADER)), sizeof(sh)))
                break;
            if ((sh.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0) {
                out.text_base = base + sh.VirtualAddress;
                out.text_size = sh.Misc.VirtualSize ? sh.Misc.VirtualSize : sh.SizeOfRawData;
                break;
            }
        }
    }
    if (out.text_base == 0 || out.text_size == 0) {
        out.text_base = base + 0x1000u;
        out.text_size = 0x05F3F966u;
    }
    return true;
}

bool seh_scan_segment(uintptr_t seg_start, size_t limit, const uint8_t* bytes, const uint8_t* mask,
                     size_t plen, bool require_unique, uintptr_t& first, int& hits) noexcept {
    __try {
        const auto* p = reinterpret_cast<const uint8_t*>(seg_start);
        const uint8_t first_b = bytes[0];
        const uint8_t first_m = mask[0];
        for (size_t i = 0; i < limit; ++i) {
            if (first_m && p[i] != first_b) continue;
            bool ok = true;
            for (size_t j = 1; j < plen; ++j) {
                if (mask[j] && p[i + j] != bytes[j]) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                if (hits == 0) first = seg_start + i;
                hits++;
                if (!require_unique || hits >= 2) {
                    return true; // stop scanning
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Skip faulting region safely.
    }
    return false;
}

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parse_pattern(const char* pattern, std::vector<uint8_t>& bytes, std::vector<uint8_t>& mask) noexcept {
    bytes.clear();
    mask.clear();
    if (!pattern) return false;
    const char* p = pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '?') {
            bytes.push_back(0);
            mask.push_back(0);
            p++;
            if (*p == '?') p++;
        } else {
            const int hi = hex_nibble(p[0]);
            const int lo = p[1] ? hex_nibble(p[1]) : -1;
            if (hi < 0 || lo < 0) return false;
            bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
            mask.push_back(1);
            p += 2;
        }
    }
    return !bytes.empty();
}

} // namespace

bool is_canonical_ptr(uintptr_t addr) noexcept {
    return addr >= 0x10000u && addr <= kMaxUserAddress;
}

bool is_readable(uintptr_t addr, size_t len) noexcept {
    if (!is_canonical_ptr(addr) || len == 0) return false;
    if (addr > (std::numeric_limits<uintptr_t>::max)() - len || addr + len > kMaxUserAddress + 1u) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0 || (mbi.Protect & kReadMask) == 0) return false;
    const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return addr + len <= end;
}

bool is_writable(uintptr_t addr, size_t len) noexcept {
    if (!is_canonical_ptr(addr) || len == 0) return false;
    if (addr > (std::numeric_limits<uintptr_t>::max)() - len || addr + len > kMaxUserAddress + 1u) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0 || (mbi.Protect & kWriteMask) == 0) return false;
    const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return addr + len <= end;
}

bool safe_read(uintptr_t addr, void* dst, size_t len) noexcept {
    if (!dst || !is_readable(addr, len)) return false;
    return seh_memcpy(dst, reinterpret_cast<const void*>(addr), len);
}

bool safe_write(uintptr_t addr, const void* src, size_t len) noexcept {
    if (!src || !is_writable(addr, len)) return false;
    return seh_memcpy(reinterpret_cast<void*>(addr), src, len);
}

bool find_scarlett_image(ImageInfo& out) noexcept {
    // Fast path: check preferred Xbox Series base 0x140000000 first.
    {
        MEMORY_BASIC_INFORMATION mbi{};
        const uintptr_t preferred = 0x140000000ull;
        if (VirtualQuery(reinterpret_cast<const void*>(preferred), &mbi, sizeof(mbi)) &&
            mbi.State == MEM_COMMIT &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0 &&
            (mbi.Protect & kReadMask) != 0) {
            if (check_pe_scarlett(preferred, mbi.RegionSize, out)) {
                return true;
            }
        }
    }

    // Full virtual address space scan (works under any ASLR / loader relocation).
    uintptr_t cur = 0x10000ull;
    while (cur < kMaxUserAddress) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) break;
        const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const size_t rsize = mbi.RegionSize;
        if (mbi.State == MEM_COMMIT &&
            mbi.AllocationBase == mbi.BaseAddress &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0 &&
            (mbi.Protect & kReadMask) != 0 &&
            rsize >= 0x1000) {
            if (check_pe_scarlett(base, rsize, out)) {
                return true;
            }
        }
        const uintptr_t next = base + rsize;
        if (next <= cur) break;
        cur = next;
    }
    return false;
}

uintptr_t scan_pattern(uintptr_t start, size_t size, const char* pattern, bool require_unique, int* out_hits) noexcept {
    if (out_hits) *out_hits = 0;
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask;
    if (!parse_pattern(pattern, bytes, mask)) return 0;
    const size_t plen = bytes.size();
    if (size < plen) return 0;

    uintptr_t first = 0;
    int hits = 0;

    // Walk committed readable sub-regions safely in case .text has guard/unmapped pages.
    const uintptr_t range_end = start + size;
    uintptr_t cur = start;
    while (cur < range_end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) break;
        const uintptr_t rbase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t rend = rbase + mbi.RegionSize;
        const uintptr_t seg_start = (cur > rbase) ? cur : rbase;
        const uintptr_t seg_end = (range_end < rend) ? range_end : rend;

        if (mbi.State == MEM_COMMIT &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0 &&
            (mbi.Protect & kReadMask) != 0 &&
            seg_end > seg_start && (seg_end - seg_start) >= plen) {
            const size_t limit = (seg_end - seg_start) - plen + 1;
            if (seh_scan_segment(seg_start, limit, bytes.data(), mask.data(), plen, require_unique, first, hits)) {
                if (out_hits) *out_hits = hits;
                return require_unique ? 0 : first;
            }
        }
        if (rend <= cur) break;
        cur = rend;
    }

    if (out_hits) *out_hits = hits;
    return (hits == 1) ? first : 0;
}

uintptr_t resolve_rip_rel(uintptr_t insn_addr, size_t disp_offset, size_t insn_len) noexcept {
    int32_t disp = 0;
    if (!read_val(insn_addr + disp_offset, disp)) return 0;
    return static_cast<uintptr_t>(static_cast<int64_t>(insn_addr + insn_len) + static_cast<int64_t>(disp));
}

InlineHook12::~InlineHook12() {
    uninstall();
}

bool InlineHook12::install(uintptr_t target, void* detour, const uint8_t expected_prologue[12]) noexcept {
    if (installed_ || !target || !detour || !expected_prologue) return false;

    uint8_t cur[12]{};
    if (!safe_read(target, cur, 12)) return false;
    if (std::memcmp(cur, expected_prologue, 12) != 0) return false;

    // Allocate RW page for trampoline (no rel32 reach restriction — uses 14-byte indirect jmp).
    void* mem = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) return false;

    uint8_t* code = static_cast<uint8_t*>(mem);
    // [0..11]: original 12 position-independent prologue bytes
    std::memcpy(code, expected_prologue, 12);
    // [12..17]: FF 25 00 00 00 00 (jmp qword ptr [rip+0])
    code[12] = 0xFF;
    code[13] = 0x25;
    code[14] = 0x00;
    code[15] = 0x00;
    code[16] = 0x00;
    code[17] = 0x00;
    // [18..25]: absolute resume target (target + 12)
    const uint64_t resume = static_cast<uint64_t>(target + 12);
    std::memcpy(code + 18, &resume, 8);

    DWORD old_tramp = 0;
    if (!VirtualProtect(mem, 4096, PAGE_EXECUTE_READ, &old_tramp)) {
        VirtualFree(mem, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), mem, 26);

    // Patch target entry with 12-byte: mov rax, imm64; jmp rax (rax is volatile on Win64 entry).
    uint8_t patch[12];
    patch[0] = 0x48;
    patch[1] = 0xB8;
    const uint64_t dest = reinterpret_cast<uint64_t>(detour);
    std::memcpy(patch + 2, &dest, 8);
    patch[10] = 0xFF;
    patch[11] = 0xE0;

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(target), 12, PAGE_EXECUTE_READWRITE, &old_prot)) {
        VirtualFree(mem, 0, MEM_RELEASE);
        return false;
    }

    std::memcpy(saved_, cur, 12);
    const bool ok = seh_memcpy(reinterpret_cast<void*>(target), patch, 12);
    DWORD unused = 0;
    VirtualProtect(reinterpret_cast<void*>(target), 12, old_prot, &unused);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(target), 12);

    if (!ok) {
        VirtualFree(mem, 0, MEM_RELEASE);
        return false;
    }

    target_ = target;
    trampoline_ = mem;
    installed_ = true;
    return true;
}

void InlineHook12::uninstall() noexcept {
    if (!installed_) return;
    DWORD old_prot = 0;
    if (VirtualProtect(reinterpret_cast<void*>(target_), 12, PAGE_EXECUTE_READWRITE, &old_prot)) {
        seh_memcpy(reinterpret_cast<void*>(target_), saved_, 12);
        DWORD unused = 0;
        VirtualProtect(reinterpret_cast<void*>(target_), 12, old_prot, &unused);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(target_), 12);
    }
    // Intentionally do not VirtualFree trampoline_ if game threads might still be inside it at process exit.
    target_ = 0;
    installed_ = false;
}

} // namespace burnout::mem
