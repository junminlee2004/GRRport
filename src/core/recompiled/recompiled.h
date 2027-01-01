// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include "common/types.h"

// Recompiled mode: the game runs from C recompiled from its executable, and a CPU runtime executes
// every other guest instruction (an interpreter on x86-64, a translator on arm64). Host code calls
// guest code through Call, a direct call in native mode, or one of the entries below.
namespace Core::Recompiled {

/// Reads the settings, before any thread runs. Recompiled mode is on when the build has it and
/// recompiled_library names the executable's library. Off x86-64 an empty setting means the
/// libraries made on this machine (build.h).
void Configure();

/// Whether the game runs in recompiled mode.
bool Enabled();

/// In recompiled mode: the executable's library, which the others are beside.
const std::string& Library();

/// Recompiled mode: [start, start + size) holds guest code, which only the runtime executes.
void AddGuestCode(VAddr start, u64 size);

/// Whether address lies in guest code.
bool IsGuestCode(VAddr address);

/// Recompiled mode: makes a write to guest code at [address, address + size) take effect.
void Invalidate(VAddr address, u64 size);

/// Recompiled mode, after LoadLibrary, before a write to the executable's code: the recompiled
/// functions that hold those bytes and do not read them as they run go to the runtime, so that the
/// write takes effect.
void CheckWrite(VAddr address, u64 size);

/// Recompiled mode, after LoadLibrary and a write to the executable's code at
/// [address, address + size): the recompiled functions that hold those bytes run the version
/// compiled from their code as it is now, or go to the runtime when the library has none.
void Rewritten(VAddr address, u64 size);

/// Recompiled mode, after the host switched the code at addresses, which it does as the game runs,
/// to one of its states (0 to 3): the recompiled functions that hold it run their versions of that
/// state. A state always means the same code.
void Switched(std::span<const VAddr> addresses, u32 state);

/// Recompiled mode: [start, start + size) holds hook code of the host (stubs that hooked code
/// jumps to), which the recompiled C's hook points run where the code was hooked.
void AddHookCode(VAddr start, u64 size);

/// Recompiled mode, after the hook code is written and before guest code runs it: loads its
/// recompiled C, hooks.so beside the executable's library and the libraries in the folder hooks
/// there. Other hook code is interpreted, unless this start can build its library and start again.
void LoadHookLibrary();

/// The guest registers a hook of a recompiled function sees.
struct HookCpu {
    enum Register : u32 { Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi, R8, R9, R10, R11 };
    u64 r[16];
    u64 rip;
    u64 flags;
    u8 v[16][32];
    // How many calls of guest code by host code the thread is in.
    int depth;
};

/// A hook at a recompiled function's entry, run at each call with the registers as the caller left
/// them. It returns with rip at the call's return address. function(cpu) runs the function.
using EntryHook = void (*)(HookCpu* cpu, void* data, void (*function)(HookCpu* cpu));

/// Recompiled mode, after LoadLibrary: each call of the recompiled function at address runs
/// hook(cpu, data, ...) instead. If unhooked is not 0, it is guest code the game does not run, and
/// a call of it runs the function itself. False when no recompiled function starts at address.
bool HookEntry(VAddr address, EntryHook hook, void* data, VAddr unhooked);

/// A function as recompiled code calls it (GUEST_CALL in the runtime): rsp points at the return
/// address, and r9 is in cpu.
using GuestLanes [[gnu::vector_size(16)]] = u32;
struct GuestResult {
    u64 rax;
    u64 rdx;
    GuestLanes xmm0;
    GuestLanes xmm1;
};
typedef __attribute__((swiftcall)) GuestResult (*GuestEntry)(
    u64 rsp, u64 rdi, u64 rsi, u64 rdx, u64 rcx, u64 r8, GuestLanes xmm0, GuestLanes xmm1,
    GuestLanes xmm2, GuestLanes xmm3, GuestLanes xmm4, GuestLanes xmm5, GuestLanes xmm6,
    GuestLanes xmm7, __attribute__((swift_context)) HookCpu* cpu);

/// What runs in place of a game function: its code and, for a host function that Host names, the
/// entry that recompiled code calls it through, and whether it takes vectors.
struct Replacement {
    Replacement(const void* code_, GuestEntry entry_ = nullptr, bool vectors_ = false)
        : code{code_}, entry{entry_}, vectors{vectors_} {}

    const void* code;
    GuestEntry entry;
    bool vectors;
};

/// As HookEntry, with a host function in the recompiled one's place.
bool HookHost(VAddr address, const Replacement& function, VAddr unhooked);

/// Recompiled mode, before the hook code runs: its calls of a host function that Host names go
/// through the function's entry.
void NameHost(const Replacement& function);

/// Recompiled mode, in a host function that guest code called: how to call the function at address
/// at once, on the state cpu with the stack pointer rsp; its rsp and rip are the caller's to keep.
/// nullptr when only CallGuest can call it.
GuestEntry FindGuest(VAddr address, HookCpu*& cpu, u64& rsp);

/// The guest return address that a value on the guest stack stands for.
VAddr GuestReturn(u64 value);

/// Recompiled mode: loads the recompiled C for the executable at image_base. It runs once, after
/// the executable is patched and before it is hooked and guest code runs.
void LoadLibrary(VAddr image_base);

/// Recompiled mode, after LoadLibrary: loads the recompiled C of the game module name, loaded at
/// image_base, from name.so next to the executable's library, when that file exists.
void LoadModuleLibrary(const std::string& name, VAddr image_base);

/// Recompiled mode: gives the calling thread its guest thread pointer.
void SetThreadPointer(void* tcb);

/// In a bus error's handler, with its context: whether the fault is an unaligned access of the
/// runtime's translated code (arm64), which the call then makes.
bool HandleAlignmentFault(void* context);

/// Recompiled mode: the floating-point control words of the calling thread's guest code.
void GetFpControl(u32* mxcsr, u16* fcw);

/// Recompiled mode: gives the calling thread these floating-point control words.
void SetFpControl(u32 mxcsr, u16 fcw);

/// The registers of a call into guest code: the first `integers` of gpr in rdi, rsi, rdx, rcx, r8
/// and r9, the first stack_count of stack_arguments after them, the first `vectors` of xmm in
/// xmm0-7. Its results are rax, rdx, xmm0 and xmm1.
struct GuestRegisters {
    u64 gpr[6];
    u64 stack_arguments[4];
    u8 xmm[8][16];
    u32 integers;
    u32 stack_count;
    u32 vectors;
    u64 out_gpr[2];
    u8 out_xmm[2][16];
};

/// Recompiled mode: calls the guest function at function with registers.
void CallGuest(VAddr function, GuestRegisters& registers);

/// Recompiled mode: runs a guest thread's start routine on its guest stack and returns its
/// result.
void* RunThread(VAddr function, void* arg, void* stack, u64 stack_size);

/// Recompiled mode: starts the executable's entry on the guest stack the kernel would give it:
/// params' first two words on top, params in rdi and exit_function in rsi.
[[noreturn]] void RunEntry(VAddr entry, const void* params, const void* exit_function, void* stack,
                           u64 stack_size);

/// Recompiled mode: a stub of `size` bytes in guest code, for code the host writes.
u8* AllocateGuestCode(u64 size);

/// Recompiled mode, in a host function guest code called: the guest return address of that call
/// (past the guest's call instruction), or 0 when the thread is in no such call.
VAddr ImportReturn();

/// Recompiled mode, in a host function guest code called: the guest's stack pointer.
u64 GuestStackPointer();

/// In a host function guest code called, given its own return address: the guest return address of
/// the call, which recompiled mode keeps on the guest stack.
VAddr GuestCaller(const void* return_address);

/// Recompiled mode: runs a fiber's entry with its two arguments on the guest stack that ends at
/// stack_end. Returns only when the entry returns.
void RunFiber(VAddr entry, u64 arg_on_initialize, u64 arg_on_run_to, void* stack_end);

/// Recompiled mode: a side that guest code switches away from in the middle of a call and back
/// to, on one host thread at a time (a fiber, or the thread that runs fibers). A fiber has a host
/// stack and a guest CPU state of its own.
class HostFiber {
public:
    /// The calling thread's own side, which its fibers switch back to.
    HostFiber();
    /// A fiber, which runs entry(arg) on its own host stack from the first switch to it on.
    HostFiber(void (*entry)(void*), void* arg);
    ~HostFiber();
    HostFiber(const HostFiber&) = delete;
    HostFiber& operator=(const HostFiber&) = delete;

    /// Leaves this side, the calling one, for to. Returns when a switch comes back to it.
    void SwitchTo(HostFiber& to);

private:
    void* stack = nullptr;
    u64 stack_size = 0;
    void* stack_pointer = nullptr;
    void* context = nullptr;
};

namespace Detail {

// What the runtime keeps for EnterGuest (cpu_internal.h there): this thread's state, and the
// executable's recompiled functions by sixteenths of its code from base.
extern "C" constinit thread_local HookCpu* guest_cpu_thread;
struct GuestEntries {
    const GuestEntry* entries;
    u64 count;
    VAddr base;
};
extern "C" GuestEntries guest_cpu_recomp_entries;

// As FindGuest, at once for a function of the executable.
inline GuestEntry EnterGuest(VAddr address, HookCpu*& cpu, u64& rsp) {
    const u64 slot = std::rotr(address - guest_cpu_recomp_entries.base, 4);
    cpu = guest_cpu_thread;
    if (slot < guest_cpu_recomp_entries.count && cpu != nullptr && cpu->depth != 0) {
        const auto& kept = guest_cpu_recomp_entries.entries[slot];
        if (const GuestEntry entry =
                std::atomic_ref{const_cast<GuestEntry&>(kept)}.load(std::memory_order_relaxed)) {
            // Below the guest's red zone, as the runtime's push_call places a call.
            rsp = ((cpu->r[HookCpu::Rsp] - 192) & ~u64{15}) - 8;
            *reinterpret_cast<u64*>(rsp) = 0x700000000000 + (static_cast<u64>(cpu->depth) + 1) * 16;
            return entry;
        }
    }
    return FindGuest(address, cpu, rsp);
}

// Floating-point values and vectors of 16 bytes.
template <typename T>
inline constexpr bool IsVector = std::is_floating_point_v<T>;
template <typename T>
    requires(!std::is_scalar_v<T> && !std::is_class_v<T> && !std::is_reference_v<T> &&
             !std::is_void_v<T>)
inline constexpr bool IsVector<T> = sizeof(T) == 16;

// Whether a function takes vectors.
template <typename>
inline constexpr bool TakesVectors = false;
template <typename R, typename... Args>
inline constexpr bool TakesVectors<PS4_SYSV_ABI R (*)(Args...)> = (IsVector<Args> || ...);

// Whether a function has each argument and its result in a register of its own.
template <typename>
inline constexpr bool InRegisters = false;
template <typename R, typename... Args>
inline constexpr bool InRegisters<PS4_SYSV_ABI R (*)(Args...)> =
    !(std::is_class_v<R> || ... || std::is_class_v<Args>) &&
    ((IsVector<Args> ? 0 : 1) + ... + 0) <= 6 && ((IsVector<Args> ? 1 : 0) + ... + 0) <= 8;

// An integer argument's register.
template <typename T>
u64 Word(std::type_identity_t<T> value) {
    if constexpr (std::is_reference_v<T>) {
        return reinterpret_cast<u64>(&value);
    } else if constexpr (std::is_pointer_v<T>) {
        return reinterpret_cast<u64>(value);
    } else {
        static_assert(std::is_integral_v<T> || std::is_enum_v<T>, "unsupported guest argument");
        return static_cast<u64>(value);
    }
}

template <typename T>
void Pass(GuestRegisters& registers, u32& gpr, u32& xmm, std::type_identity_t<T> value) {
    if constexpr (IsVector<T>) {
        // The whole register at once, as it is read.
        using Lanes [[gnu::vector_size(16)]] = T;
        const Lanes lanes{value};
        std::memcpy(registers.xmm[xmm++], &lanes, sizeof(lanes));
    } else {
        const u64 word = Word<T>(value);
        if (gpr < 6) {
            registers.gpr[gpr] = word;
        } else {
            registers.stack_arguments[gpr - 6] = word;
        }
        ++gpr;
    }
}

// An integer, or nothing, from its register.
template <typename T>
T FromWord(u64 word) {
    if constexpr (std::is_void_v<T>) {
        return;
    } else if constexpr (std::is_reference_v<T>) {
        return *reinterpret_cast<std::remove_reference_t<T>*>(word);
    } else if constexpr (std::is_pointer_v<T>) {
        return reinterpret_cast<T>(word);
    } else if constexpr (std::is_same_v<T, bool>) {
        return (word & 0xff) != 0;
    } else {
        static_assert(std::is_integral_v<T> || std::is_enum_v<T>, "unsupported guest value");
        return static_cast<T>(word);
    }
}

template <typename R>
R Result(const GuestRegisters& registers) {
    if constexpr (IsVector<R>) {
        R value;
        std::memcpy(&value, registers.out_xmm[0], sizeof(value));
        return value;
    } else if constexpr (std::is_class_v<R>) {
        // A struct of floats or doubles: 8 bytes in each register.
        static_assert(std::is_trivially_copyable_v<R> && sizeof(R) <= 2 * sizeof(u64),
                      "unsupported guest result");
        R value;
        std::memcpy(&value, registers.out_xmm[0], std::min(sizeof(R), sizeof(u64)));
        if constexpr (sizeof(R) > sizeof(u64)) {
            std::memcpy(reinterpret_cast<u8*>(&value) + sizeof(u64), registers.out_xmm[1],
                        sizeof(R) - sizeof(u64));
        }
        return value;
    } else {
        return FromWord<R>(registers.out_gpr[0]);
    }
}

// Each argument's place among those of its kind, integer or vector.
template <typename... Args>
inline constexpr auto Places = [] {
    std::array<u32, sizeof...(Args) + 1> places{};
    [[maybe_unused]] u32 i = 0;
    [[maybe_unused]] u32 integers = 0;
    [[maybe_unused]] u32 vectors = 0;
    ((places[i++] = IsVector<Args> ? vectors++ : integers++), ...);
    return places;
}();

template <typename T>
T Argument(std::span<const u64> integers, const std::array<GuestLanes, 8>& vectors, u32 place) {
    if constexpr (IsVector<T>) {
        T value;
        std::memcpy(&value, &vectors[place], sizeof(value));
        return value;
    } else {
        return FromWord<T>(integers[place]);
    }
}

// Whether a host function can have an entry: no struct among its arguments and result.
template <typename>
inline constexpr bool CanEnter = false;
template <typename R, typename... Args>
inline constexpr bool CanEnter<PS4_SYSV_ABI R (*)(Args...)> =
    !(std::is_class_v<R> || ... || std::is_class_v<Args>) &&
    ((IsVector<Args> ? 1 : 0) + ... + 0) <= 8;

// The entry of a host function that CanEnter.
template <auto Function>
struct HostEntry;
template <typename R, typename... Args, PS4_SYSV_ABI R (*Function)(Args...)>
struct HostEntry<Function> {
    static __attribute__((swiftcall)) GuestResult Run(u64 rsp, u64 rdi, u64 rsi, u64 rdx, u64 rcx,
                                                      u64 r8, GuestLanes xmm0, GuestLanes xmm1,
                                                      GuestLanes xmm2, GuestLanes xmm3,
                                                      GuestLanes xmm4, GuestLanes xmm5,
                                                      GuestLanes xmm6, GuestLanes xmm7,
                                                      __attribute__((swift_context)) HookCpu* cpu) {
        cpu->r[HookCpu::Rsp] = rsp; // for the guest code that the function calls
        constexpr u32 Integers = ((IsVector<Args> ? 0 : 1) + ... + 0);
        std::array<u64, std::max(Integers, 6u)> integers{rdi, rsi, rdx,
                                                         rcx, r8,  cpu->r[HookCpu::R9]};
        for (u32 i = 6; i < Integers; i++) { // on the guest's stack, above the return address
            integers[i] = reinterpret_cast<const u64*>(rsp)[1 + i - 6];
        }
        const std::array<GuestLanes, 8> vectors{xmm0, xmm1, xmm2, xmm3, xmm4, xmm5, xmm6, xmm7};
        const auto run = [&]<size_t... I>(std::index_sequence<I...>) {
            return Function(Argument<Args>(integers, vectors, Places<Args...>[I])...);
        };
        constexpr auto All = std::index_sequence_for<Args...>{};
        if constexpr (std::is_void_v<R>) {
            run(All);
            return {};
        } else if constexpr (IsVector<R>) {
            const R value = run(All);
            GuestResult result{};
            std::memcpy(&result.xmm0, &value, sizeof(value));
            return result;
        } else {
            return {.rax = Word<R>(run(All))};
        }
    }
};

template <auto Function>
constexpr GuestEntry EntryOf() {
    if constexpr (CanEnter<decltype(Function)>) {
        return &HostEntry<Function>::Run;
    } else {
        return nullptr;
    }
}

// The call that EnterGuest gave an entry for.
template <typename R, typename... Args>
R CallEntry(GuestEntry entry, HookCpu& cpu, u64 rsp, std::type_identity_t<Args>... args) {
    std::array<u64, 6> integers{};
    std::array<GuestLanes, 8> vectors{};
    u32 gpr = 0;
    u32 xmm = 0;
    const auto pass = [&]<typename T>(std::type_identity<T>, std::type_identity_t<T> value) {
        if constexpr (IsVector<T>) {
            // The whole register at once, as it is read.
            using Lanes [[gnu::vector_size(16)]] = T;
            const Lanes lanes{value};
            std::memcpy(&vectors[xmm++], &lanes, sizeof(lanes));
        } else {
            integers[gpr++] = Word<T>(value);
        }
    };
    (pass(std::type_identity<Args>{}, args), ...);
    if (gpr > 5) {
        cpu.r[HookCpu::R9] = integers[5];
    }
    const u64 own_rsp = cpu.r[HookCpu::Rsp];
    const u64 own_rip = cpu.rip;
    GuestResult result;
    if constexpr ((IsVector<Args> || ...)) {
        result = entry(rsp, integers[0], integers[1], integers[2], integers[3], integers[4],
                       vectors[0], vectors[1], vectors[2], vectors[3], vectors[4], vectors[5],
                       vectors[6], vectors[7], &cpu);
    } else {
        // Each argument has a register of its own, so the vectors can be left out.
        typedef __attribute__((swiftcall)) GuestResult (*Entry)(
            u64, u64, u64, u64, u64, u64, __attribute__((swift_context)) HookCpu*);
        result = reinterpret_cast<Entry>(entry)(rsp, integers[0], integers[1], integers[2],
                                                integers[3], integers[4], &cpu);
    }
    cpu.r[HookCpu::Rsp] = own_rsp;
    cpu.rip = own_rip;
    if constexpr (IsVector<R>) {
        R value;
        std::memcpy(&value, &result.xmm0, sizeof(value));
        return value;
    } else {
        return FromWord<R>(result.rax);
    }
}

} // namespace Detail

/// A host function to run in place of a game function of the same type.
template <auto Function>
inline const Replacement Host{reinterpret_cast<const void*>(Function), Detail::EntryOf<Function>(),
                              Detail::TakesVectors<decltype(Function)>};

/// Calls function: guest code in recompiled mode through the runtime, otherwise directly.
template <typename R, typename... Args>
R Call(PS4_SYSV_ABI R (*function)(Args...), std::type_identity_t<Args>... args) {
    if (!Enabled()) {
        return function(args...);
    }
    if constexpr (Detail::InRegisters<decltype(function)>) {
        HookCpu* cpu;
        u64 rsp;
        if (const GuestEntry entry =
                Detail::EnterGuest(reinterpret_cast<VAddr>(function), cpu, rsp)) {
            return Detail::CallEntry<R, Args...>(entry, *cpu, rsp, args...);
        }
    }
    if (!IsGuestCode(reinterpret_cast<VAddr>(function))) {
        return function(args...);
    }
    constexpr u32 integers = ((Detail::IsVector<Args> ? 0 : 1) + ... + 0);
    constexpr u32 vectors = sizeof...(Args) - integers;
    static_assert(integers <= 10, "guest calls take at most 10 integer arguments");
    static_assert(vectors <= 8, "guest calls take at most 8 vector arguments");
    GuestRegisters registers;
    std::memset(registers.gpr, 0, sizeof(registers.gpr));
    registers.integers = std::min(integers, 6u);
    registers.stack_count = integers - registers.integers;
    registers.vectors = vectors;
    u32 gpr = 0;
    u32 xmm = 0;
    (Detail::Pass<Args>(registers, gpr, xmm, args), ...);
    CallGuest(reinterpret_cast<VAddr>(function), registers);
    return Detail::Result<R>(registers);
}

} // namespace Core::Recompiled
