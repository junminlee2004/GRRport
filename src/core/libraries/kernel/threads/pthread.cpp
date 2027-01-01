// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <fmt/format.h>
#include "common/assert.h"
#include "common/thread.h"
#ifdef _WIN32
#include "common/ntapi.h"
#else
#include <csignal>
#include <pthread.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/thread_act.h>
#endif
#endif
#include "core/debug_state.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/kernel/posix_error.h"
#include "core/libraries/kernel/threads.h"
#include "core/libraries/kernel/threads/pthread.h"
#include "core/libraries/kernel/threads/thread_state.h"
#include "core/libraries/libs.h"
#include "core/memory.h"
#include "core/recompiled/recompiled.h"
#include "core/signals.h"

#if defined(ARCH_X86_64) || defined(__arm64__) || defined(__aarch64__)
extern "C" void* PS4_SYSV_ABI _runOnAnotherStack(void* arg, void* func,
                                                 void* stackb) asm("_runOnAnotherStack");
#else
void* PS4_SYSV_ABI _runOnAnotherStack(void* arg, void* func, void* stackb) {
    UNREACHABLE_MSG("_runOnAnotherStack not implemented on target architecture.");
}
#endif

namespace Libraries::Kernel {

extern PthreadAttr PthreadAttrDefault;
extern std::array<Sigaction, 128> PosixActions;

void _thread_cleanupspecific();

using ThreadDtor = void PS4_SYSV_ABI (*)();
static ThreadDtor ThreadDtors{};

static void ExitThread() {
    Pthread* curthread = g_curthread;

    /* Check if there is thread specific data: */
    if (curthread->specific != nullptr) {
        /* Run the thread-specific data destructors: */
        _thread_cleanupspecific();
    }

    auto* thread_state = ThrState::Instance();
    ASSERT(thread_state->active_threads.fetch_sub(1) != 1);

    curthread->lock->lock();
    curthread->state = PthreadState::Dead;
    ASSERT(False(curthread->flags & ThreadFlags::NeedSuspend));

    /*
     * Thread was created with initial refcount 1, we drop the
     * reference count to allow it to be garbage collected.
     */
    curthread->refcount--;
    thread_state->TryCollect(curthread); /* thread lock released */

    Core::NativeThread* native_thr = curthread->native_thr.get();

    /*
     * Kernel will do wakeup at the address, so joiner thread
     * will be resumed if it is sleeping at the address.
     */
    {
        std::scoped_lock wait_lock{curthread->join_wait_mutex};
        curthread->tid.store(TidTerminated, std::memory_order_release);
        curthread->join_wait_cv.notify_all();
    }
    curthread->tid.notify_all();

    native_thr->Exit();
    UNREACHABLE();
    /* Never reach! */
}

void PS4_SYSV_ABI posix_pthread_exit(void* status) {
    Pthread* curthread = g_curthread;

    /* Check if this thread is already in the process of exiting: */
    ASSERT_MSG(!curthread->cancelling, "Thread {} has called pthread_exit from a destructor",
               fmt::ptr(curthread));

    /* Flag this thread as exiting. */
    curthread->cancelling = true;

    /* Save the return value: */
    curthread->ret = status;
    while (!curthread->cleanup.empty()) {
        PthreadCleanup* old = curthread->cleanup.front();
        curthread->cleanup.pop_front();
        Core::Recompiled::Call(old->routine, old->routine_arg);
        if (old->onheap) {
            delete old;
        }
    }
    if (ThreadDtors) {
        Core::Recompiled::Call(ThreadDtors);
    }
    ExitThread();
}

static int JoinThread(PthreadT pthread, void** thread_return, const OrbisKernelTimespec* abstime) {
    Pthread* curthread = g_curthread;

    if (pthread == nullptr) {
        return POSIX_EINVAL;
    }

    if (pthread == curthread) {
        return POSIX_EDEADLK;
    }

    auto* thread_state = ThrState::Instance();
    if (int ret = thread_state->FindThread(pthread, true); ret != 0) {
        return POSIX_ESRCH;
    }

    int ret = 0;
    if (True(pthread->flags & ThreadFlags::Detached)) {
        ret = POSIX_EINVAL;
    } else if (pthread->joiner != nullptr) {
        /* Multiple joiners are not supported. */
        ret = POSIX_ENOTSUP;
    }
    if (ret) {
        pthread->lock->unlock();
        return ret;
    }
    /* Set the running thread to be the joiner: */
    pthread->joiner = curthread;
    {
        std::scoped_lock lock{*curthread->lock};
        curthread->join_target = pthread;
    }
    pthread->lock->unlock();

    const auto backout_join = [](void* arg) PS4_SYSV_ABI {
        auto* pthread2 = static_cast<Pthread*>(arg);
        Pthread* current = g_curthread;
        {
            std::scoped_lock lk{*current->lock};
            current->join_target = nullptr;
        }
        std::scoped_lock lk{*pthread2->lock};
        pthread2->joiner = nullptr;
    };

    PthreadCleanup cup{backout_join, pthread, 0};
    curthread->cleanup.push_front(&cup);

    std::unique_lock wait_lock{pthread->join_wait_mutex};
    const auto finished = [&] {
        return pthread->tid.load(std::memory_order_acquire) == TidTerminated;
    };
    while (pthread->tid.load(std::memory_order_acquire) != TidTerminated) {
        if (abstime == nullptr) {
            pthread->join_wait_cv.wait(wait_lock, finished);
        } else if (!pthread->join_wait_cv.wait_until(wait_lock, abstime->TimePoint(), finished)) {
            ret = POSIX_ETIMEDOUT;
            break;
        }
    }
    wait_lock.unlock();

    {
        std::scoped_lock lock{*curthread->lock};
        curthread->join_target = nullptr;
    }
    curthread->cleanup.pop_front();

    if (ret == POSIX_ETIMEDOUT) {
        backout_join(pthread);
        return ret;
    }

    void* tmp = pthread->ret;
    pthread->lock->lock();
    pthread->flags |= ThreadFlags::Detached;
    pthread->joiner = nullptr;
    thread_state->TryCollect(pthread); /* thread lock released */
    if (thread_return != nullptr) {
        *thread_return = tmp;
    }

    return 0;
}

int PS4_SYSV_ABI posix_pthread_join(PthreadT pthread, void** thread_return) {
    return JoinThread(pthread, thread_return, nullptr);
}

int PS4_SYSV_ABI posix_pthread_detach(PthreadT pthread) {
    if (pthread == nullptr) {
        return POSIX_EINVAL;
    }

    auto* thread_state = ThrState::Instance();
    if (int ret = thread_state->FindThread(pthread, true); ret != 0) {
        return ret;
    }

    /* Check if the thread is already detached or has a joiner. */
    if (True(pthread->flags & ThreadFlags::Detached) || pthread->joiner != nullptr) {
        pthread->lock->unlock();
        return POSIX_EINVAL;
    }

    /* Flag the thread as detached. */
    pthread->flags |= ThreadFlags::Detached;
    thread_state->TryCollect(pthread); /* thread lock released */
    return 0;
}

#ifdef WIN32
static DWORD RunThread(void* arg) {
#else
static void* RunThread(void* arg) {
#endif
    auto* curthread = static_cast<Pthread*>(arg);
    g_curthread = curthread;
    Common::SetCurrentThreadName(curthread->name.c_str());
    DebugState.AddCurrentThreadToGuestList();
    Core::InitializeTLS();

    curthread->native_thr->Initialize();

    /* Run the current thread's start routine with argument: */
    void* ret;
    const auto start = reinterpret_cast<VAddr>(curthread->start_routine);
    if (Core::Recompiled::Enabled()) {
        // A guest start routine runs on the guest stack, a host one on the host thread's.
        Core::Recompiled::SetFpControl(curthread->creator_mxcsr, curthread->creator_fcw);
        ret =
            Core::Recompiled::IsGuestCode(start)
                ? Core::Recompiled::RunThread(start, curthread->arg, curthread->attr.stackaddr_attr,
                                              curthread->attr.stacksize_attr)
                : curthread->start_routine(curthread->arg);
    } else {
        auto* const stack =
            (void*)(((size_t)curthread->attr.stackaddr_attr + curthread->attr.stacksize_attr) &
                    (~15));
        ret = _runOnAnotherStack(curthread->arg, (void*)curthread->start_routine, stack);
    }

    /* Remove thread from tracking */
    DebugState.RemoveCurrentThreadFromGuestList();
    posix_pthread_exit(ret);
#ifdef WIN32
    return 0;
#else
    return nullptr;
#endif
}

int PS4_SYSV_ABI posix_pthread_create_name_np(PthreadT* thread, const PthreadAttrT* attr,
                                              PthreadEntryFunc start_routine, void* arg,
                                              const char* name) {
    Pthread* curthread = g_curthread;
    auto* thread_state = ThrState::Instance();
    Pthread* new_thread = thread_state->Alloc(curthread);
    if (new_thread == nullptr) {
        return POSIX_EAGAIN;
    }

    if (attr == nullptr || *attr == nullptr) {
        new_thread->attr = PthreadAttrDefault;
    } else {
        new_thread->attr = *(*attr);
        new_thread->attr.cpusetsize = 0;
    }
    if (curthread != nullptr && new_thread->attr.sched_inherit == PthreadInheritSched) {
        if (True(curthread->attr.flags & PthreadAttrFlags::ScopeSystem)) {
            new_thread->attr.flags |= PthreadAttrFlags::ScopeSystem;
        } else {
            new_thread->attr.flags &= ~PthreadAttrFlags::ScopeSystem;
        }
        new_thread->attr.prio = curthread->attr.prio;
        new_thread->attr.sched_policy = curthread->attr.sched_policy;
    }

    static std::atomic<int> TidCounter = 1;
    new_thread->tid = ++TidCounter;

    if (new_thread->attr.stackaddr_attr == nullptr) {
        /* Add additional stack space for the port's libraries */
        static constexpr size_t AdditionalStack = 128_KB;
        new_thread->attr.stacksize_attr += AdditionalStack;
    }

    if (thread_state->CreateStack(&new_thread->attr) != 0) {
        /* Insufficient memory to create a stack: */
        thread_state->Free(curthread, new_thread);
        return POSIX_EAGAIN;
    }

    /*
     * Write a magic value to the thread structure
     * to help identify valid ones:
     */
    new_thread->magic = Pthread::ThrMagic;
    new_thread->start_routine = start_routine;
    new_thread->arg = arg;
    if (Core::Recompiled::Enabled()) {
        Core::Recompiled::GetFpControl(&new_thread->creator_mxcsr, &new_thread->creator_fcw);
    }

    auto* memory = Core::Memory::Instance();
    if (name && memory->IsValidMapping(reinterpret_cast<VAddr>(name))) {
        new_thread->name = name;
    } else {
        new_thread->name = fmt::format("Thread{}", new_thread->tid.load());
    }

    ASSERT(new_thread->attr.suspend == 0);
    new_thread->state = PthreadState::Running;

    if (True(new_thread->attr.flags & PthreadAttrFlags::Detached)) {
        new_thread->flags |= ThreadFlags::Detached;
    }

    /* Add the new thread. */
    new_thread->refcount = 1;
    thread_state->Link(curthread, new_thread);

    /* Return thread pointer eariler so that new thread can use it. */
    (*thread) = new_thread;

    /* Create thread */
    new_thread->native_thr = std::make_unique<Core::NativeThread>(Core::NativeThread());
    int ret = new_thread->native_thr->Create(RunThread, new_thread);

    ASSERT_MSG(ret == 0, "Failed to create thread with error {}", ret);

    if (attr != nullptr && *attr != nullptr && (*attr)->cpuset != nullptr) {
        new_thread->SetAffinity((*attr)->cpuset);
    }
    if (ret) {
        *thread = nullptr;
    }
    return ret;
}

int PS4_SYSV_ABI posix_pthread_create(PthreadT* thread, const PthreadAttrT* attr,
                                      PthreadEntryFunc start_routine, void* arg) {
    return posix_pthread_create_name_np(thread, attr, start_routine, arg, nullptr);
}

int PS4_SYSV_ABI posix_pthread_getthreadid_np() {
    return g_curthread->tid;
}

int PS4_SYSV_ABI posix_pthread_equal(PthreadT thread1, PthreadT thread2) {
    return (thread1 == thread2 ? 1 : 0);
}

PthreadT PS4_SYSV_ABI posix_pthread_self() {
    return g_curthread;
}

void PS4_SYSV_ABI posix_pthread_yield() {
    std::this_thread::yield();
}

void PS4_SYSV_ABI sched_yield() {
    std::this_thread::yield();
}

int PS4_SYSV_ABI posix_getpid() {
    return GLOBAL_PID;
}

int PS4_SYSV_ABI posix_pthread_once(PthreadOnce* once_control,
                                    void PS4_SYSV_ABI (*init_routine)()) {
    for (;;) {
        auto state = once_control->state.load();
        if (state == PthreadOnceState::Done) {
            return 0;
        }
        if (state == PthreadOnceState::NeverDone) {
            if (once_control->state.compare_exchange_strong(state, PthreadOnceState::InProgress,
                                                            std::memory_order_acquire)) {
                break;
            }
        } else if (state == PthreadOnceState::InProgress) {
            if (once_control->state.compare_exchange_strong(state, PthreadOnceState::Wait,
                                                            std::memory_order_acquire)) {
                once_control->state.wait(PthreadOnceState::Wait);
            }
        } else if (state == PthreadOnceState::Wait) {
            once_control->state.wait(state);
        } else {
            return POSIX_EINVAL;
        }
    }

    const auto once_cancel_handler = [](void* arg) PS4_SYSV_ABI {
        auto* once_control2 = static_cast<PthreadOnce*>(arg);
        auto state = PthreadOnceState::InProgress;
        if (once_control2->state.compare_exchange_strong(state, PthreadOnceState::NeverDone,
                                                         std::memory_order_release)) {
            return;
        }

        once_control2->state.store(PthreadOnceState::NeverDone, std::memory_order_release);
        once_control2->state.notify_all();
    };

    PthreadCleanup cup{once_cancel_handler, once_control, 0};
    g_curthread->cleanup.push_front(&cup);
    Core::Recompiled::Call(init_routine);
    g_curthread->cleanup.pop_front();

    auto state = PthreadOnceState::InProgress;
    if (once_control->state.compare_exchange_strong(state, PthreadOnceState::Done,
                                                    std::memory_order_release)) {
        return 0;
    }
    once_control->state.store(PthreadOnceState::Done);
    once_control->state.notify_all();
    return 0;
}

int PS4_SYSV_ABI posix_pthread_getschedparam(PthreadT pthread, SchedPolicy* policy,
                                             SchedParam* param) {
    if (policy == nullptr || param == nullptr) {
        return POSIX_EINVAL;
    }

    if (pthread == g_curthread) {
        /*
         * Avoid searching the thread list when it is the current
         * thread.
         */
        std::scoped_lock lk{*g_curthread->lock};
        *policy = g_curthread->attr.sched_policy;
        param->sched_priority = g_curthread->attr.prio;
        return 0;
    }
    auto* thread_state = ThrState::Instance();
    /* Find the thread in the list of active threads. */
    if (int ret = thread_state->RefAdd(pthread, /*include dead*/ false); ret != 0) {
        return ret;
    }
    pthread->lock->lock();
    *policy = pthread->attr.sched_policy;
    param->sched_priority = pthread->attr.prio;
    pthread->lock->unlock();
    thread_state->RefDelete(pthread);
    return 0;
}

int PS4_SYSV_ABI scePthreadGetprio(PthreadT thread, int* priority) {
    SchedParam param;
    SchedPolicy policy;

    int ret = posix_pthread_getschedparam(thread, &policy, &param);
    if (ret != 0) {
        return ORBIS_KERNEL_ERROR_ESRCH;
    }
    *priority = param.sched_priority;
    return 0;
}

int PS4_SYSV_ABI posix_pthread_setprio(PthreadT thread, int prio) {
    SchedParam param;
    param.sched_priority = prio;

    auto* thread_state = ThrState::Instance();
    if (thread != g_curthread) {
        const int ret = thread_state->RefAdd(thread, /*include dead*/ false);
        if (ret != 0) {
            return ret;
        }
    }

    thread->lock->lock();
    if (thread->attr.sched_policy == SchedPolicy::Other || thread->attr.prio == prio) {
        thread->attr.prio = prio;
    } else {
        // TODO: _thr_setscheduler
        thread->attr.prio = prio;
    }

    thread->lock->unlock();
    if (thread != g_curthread) {
        thread_state->RefDelete(thread);
    }
    return 0;
}

static void SigIgnHandler(int sig) {
    LOG_DEBUG(Lib_Kernel, "called, sig: {}", sig);
}

static bool SigDflHandler(int sig) {
    switch (sig) {
    case POSIX_SIGBUS:
    case POSIX_SIGSEGV:
        return false;
    case POSIX_SIGHUP:
    case POSIX_SIGINT:
    case POSIX_SIGQUIT:
    case POSIX_SIGILL:
    case POSIX_SIGABRT:
    case POSIX_SIGEMT:
    case POSIX_SIGFPE:
    case POSIX_SIGKILL:
    case POSIX_SIGSYS:
    case POSIX_SIGPIPE:
    case POSIX_SIGALRM:
    case POSIX_SIGTERM:
    case POSIX_SIGSTOP:
    case POSIX_SIGTSTP:
    case POSIX_SIGTTIN:
    case POSIX_SIGTTOU:
    case POSIX_SIGXCPU:
    case POSIX_SIGXFSZ:
    case POSIX_SIGVTALRM:
    case POSIX_SIGPROF:
    case POSIX_SIGUSR1:
    case POSIX_SIGUSR2:
    case POSIX_SIGTRAP:
        return false;
    default:
        LOG_DEBUG(Lib_Kernel, "called, sig: {}", sig);
        return true;
    }
}

bool Pthread::IsSignalBlocked(s32 sig) const {
    const s32 index = sig - 1;
    return (guest_sigmask[index >> 5].load(std::memory_order_acquire) >> (index & 31)) & 1;
}

bool Pthread::ConsumeSignal(s32 sig) {
    auto& pending = pending_signal_counts[sig - 1];

    u32 count = pending.load(std::memory_order_acquire);
    while (count != 0) {
        if (pending.compare_exchange_weak(count, count - 1, std::memory_order_acq_rel,
                                          std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

s32 Pthread::FindPendingUnblockedSignal() const {
    for (s32 sig = 1; sig <= 128; sig++) {
        if (IsSignalBlocked(sig)) {
            continue;
        }
        if (in_sigwait.load(std::memory_order_acquire) &&
            posix_sigismember(&sigwait_set, sig) != 0) {
            continue;
        }
        if (pending_signal_counts[sig - 1].load(std::memory_order_acquire) != 0) {
            return sig;
        }
    }
    return 0;
}

bool Pthread::HasDeliverableSignal() const {
    return FindPendingUnblockedSignal() != 0;
}

#ifdef _WIN32
static void ExceptionHandler(void*, void*, void*, PCONTEXT ctx) {
    Ucontext u{ctx};
    Siginfo i{
        ._si_signo = 0,
        ._si_errno = 0,
        ._si_code = POSIX_SI_LWP,
        ._si_addr = (void*)u.uc_mcontext.mc_rip,
    };
    g_curthread->DispatchPendingSignals(&i, &u);
}
#endif

void Pthread::WakeForSignal() {
#ifdef _WIN32
    USER_APC_OPTION option;
    option.UserApcFlags = QueueUserApcFlagsSpecialUserApc;

    u64 res = NtQueueApcThreadEx(reinterpret_cast<HANDLE>(native_thr->GetHandle()), option,
                                 ExceptionHandler, nullptr, nullptr, nullptr);
    ASSERT(res == 0);
#else
    pthread_kill(reinterpret_cast<pthread_t>(native_thr->GetHandle()), SIGUSR1);
#endif
}

void Pthread::SetGuestSigmask(Sigset const& mask) {
    for (size_t i = 0; i < 4; i++) {
        guest_sigmask[i].store(mask.bits[i], std::memory_order_release);
    }
}

void Pthread::GetGuestSigmask(Sigset& mask) {
    for (size_t i = 0; i < 4; i++) {
        mask.bits[i] = guest_sigmask[i].load(std::memory_order_acquire);
    }
}

struct WrapperArgs {
    Pthread* thr;
    Sigaction const* action;
    s32 sig;
    Siginfo* info;
    Ucontext* context;
};

static void PS4_SYSV_ABI CallbackWrapper(void* arg) {
    WrapperArgs& a = *reinterpret_cast<WrapperArgs*>(arg);

    if (a.action->sa_flags & POSIX_SA_SIGINFO) {
        auto sigaction_handler = a.action->__sigaction_handler.sigaction;
        if (sigaction_handler != nullptr) {
            Core::Recompiled::Call(sigaction_handler, a.sig, a.info, a.context);
        }
    } else {
        auto signal_handler = a.action->__sigaction_handler.handler;
        if (signal_handler != nullptr) {
            Core::Recompiled::Call(signal_handler, a.sig);
        }
    }
}

bool Pthread::DispatchSignal(s32 sig, Siginfo* info, Ucontext* context) {
    if (sig < 1 || sig > 128 || IsSignalBlocked(sig)) {
        return false;
    }

    // the handler is allowed to change the installed action so a copy is needed
    const auto action = PosixActions[sig - 1];

    auto handler = action.__sigaction_handler.handler;

    if (reinterpret_cast<uintptr_t>(handler) == POSIX_SIG_IGN) {
        SigIgnHandler(sig);
        return true;
    }

    if (reinterpret_cast<uintptr_t>(handler) == POSIX_SIG_DFL) {
        return SigDflHandler(sig);
    }

    Sigset old_mask{};
    GetGuestSigmask(old_mask);

    Sigset new_mask = old_mask;

    for (size_t i = 0; i < 4; i++) {
        new_mask.bits[i] |= action.sa_mask.bits[i];
    }

    if ((action.sa_flags & POSIX_SA_NODEFER) == 0) {
        posix_sigaddset(&new_mask, sig);
    }

    SetGuestSigmask(new_mask);

    if (action.sa_flags & POSIX_SA_RESETHAND) {
        PosixActions[sig - 1] = {};
    }

    WrapperArgs arg{this, &action, sig, info, context};

    if ((action.sa_flags & POSIX_SA_ONSTACK) && !(sigaltstack.ss_flags & POSIX_SS_DISABLE) &&
        !(sigaltstack.ss_flags & POSIX_SS_ONSTACK)) {
        sigaltstack.ss_flags |= POSIX_SS_ONSTACK;

        auto* stack = reinterpret_cast<void*>(
            (reinterpret_cast<uintptr_t>(sigaltstack.ss_sp) + sigaltstack.ss_size) & (~15ull));
        _runOnAnotherStack(&arg, reinterpret_cast<void*>(CallbackWrapper), stack);

        sigaltstack.ss_flags &= ~POSIX_SS_ONSTACK;
    } else {
        CallbackWrapper(&arg);
    }

    if (context) {
        context->SyncHostFromGuest();
    }

    SetGuestSigmask(old_mask);

    if (in_sigsuspend.load(std::memory_order_acquire)) {
        sigsuspend_interrupted.store(true, std::memory_order_release);
        signal_sema.release();
    }

    return true;
}

bool Pthread::DispatchPendingSignals(Siginfo* info, Ucontext* context) {
    const s32 sig = FindPendingUnblockedSignal();
    if (sig == 0) {
        return false;
    }

    if (info) {
        info->_si_signo = sig;
    }

    if (in_sigwait.load(std::memory_order_acquire) && posix_sigismember(&sigwait_set, sig) != 0) {
        signal_sema.release();
        return false;
    }

    if (!ConsumeSignal(sig)) {
        return false;
    }

    return DispatchSignal(sig, info, context);
}

int Pthread::SetAffinity(const Cpuset* cpuset) {
    const auto processor_count = std::thread::hardware_concurrency();
    if (processor_count < 8) {
        return 0;
    }
    if (cpuset == nullptr) {
        return POSIX_EINVAL;
    }

    uintptr_t handle = native_thr->GetHandle();
    if (handle == 0) {
        return POSIX_ESRCH;
    }

    // We don't use this currently because some games gets performance problems
    // when applying affinity even on strong hardware
    /*
    u64 mask = cpuset->bits;
    #ifdef _WIN64
        DWORD_PTR affinity_mask = static_cast<DWORD_PTR>(mask);
        if (!SetThreadAffinityMask(reinterpret_cast<HANDLE>(handle), affinity_mask)) {
            return POSIX_EINVAL;
        }

    #elif defined(__linux__)
        cpu_set_t cpu_set;
        CPU_ZERO(&cpu_set);

        u64 mask = cpuset->bits;
        for (int cpu = 0; cpu < std::min(64, CPU_SETSIZE); ++cpu) {
            if (mask & (1ULL << cpu)) {
                CPU_SET(cpu, &cpu_set);
            }
        }

        int result =
            pthread_setaffinity_np(static_cast<pthread_t>(handle), sizeof(cpu_set_t), &cpu_set);
        if (result != 0) {
            return POSIX_EINVAL;
        }
    #endif
    */
    return 0;
}

int PS4_SYSV_ABI posix_pthread_getaffinity_np(PthreadT thread, size_t cpusetsize, Cpuset* cpusetp) {
    if (thread == nullptr || cpusetp == nullptr) {
        return POSIX_EINVAL;
    }

    auto* thread_state = ThrState::Instance();
    if (thread == g_curthread) {
        g_curthread->lock->lock();
    } else if (const auto ret = thread_state->FindThread(thread, /*include dead*/ false);
               ret != 0) {
        return ret;
    }

    auto* attr_ptr = &thread->attr;
    auto ret = posix_pthread_attr_getaffinity_np(&attr_ptr, cpusetsize, cpusetp);

    thread->lock->unlock();
    return ret;
}

int PS4_SYSV_ABI posix_pthread_setaffinity_np(PthreadT thread, size_t cpusetsize,
                                              const Cpuset* cpusetp) {
    if (thread == nullptr || cpusetp == nullptr) {
        return POSIX_EINVAL;
    }

    auto* thread_state = ThrState::Instance();
    if (thread == g_curthread) {
        g_curthread->lock->lock();
    } else if (const auto ret = thread_state->FindThread(thread, /*include dead*/ false);
               ret != 0) {
        return ret;
    }

    auto* attr_ptr = &thread->attr;
    auto ret = posix_pthread_attr_setaffinity_np(&attr_ptr, cpusetsize, cpusetp);

    if (ret == ORBIS_OK) {
        ret = thread->SetAffinity(thread->attr.cpuset);
    }

    thread->lock->unlock();
    return ret;
}

int PS4_SYSV_ABI scePthreadGetaffinity(PthreadT thread, u64* mask) {
    Cpuset cpuset;
    const int ret = posix_pthread_getaffinity_np(thread, sizeof(Cpuset), &cpuset);
    if (ret == 0) {
        *mask = cpuset.bits;
    }
    return ret;
}

int PS4_SYSV_ABI scePthreadSetaffinity(PthreadT thread, const u64 mask) {
    const Cpuset cpuset = {.bits = mask};
    return posix_pthread_setaffinity_np(thread, sizeof(Cpuset), &cpuset);
}

void RegisterThread(Core::Loader::SymbolsResolver* sym) {
    // Posix
    LIB_FUNCTION("EotR8a3ASf4", "libScePosix", 1, "libkernel", posix_pthread_self);
    LIB_FUNCTION("h9CcP3J0oVM", "libScePosix", 1, "libkernel", posix_pthread_join);
    LIB_FUNCTION("Jmi+9w9u0E4", "libScePosix", 1, "libkernel", posix_pthread_create_name_np);

    // Posix-Kernel

    // Orbis
    LIB_FUNCTION("14bOACANTBo", "libkernel", 1, "libkernel", ORBIS(posix_pthread_once));
    LIB_FUNCTION("6UgtwV+0zb4", "libkernel", 1, "libkernel", ORBIS(posix_pthread_create_name_np));
    LIB_FUNCTION("4qGrR6eoP9Y", "libkernel", 1, "libkernel", ORBIS(posix_pthread_detach));
    LIB_FUNCTION("onNY9Byn-W8", "libkernel", 1, "libkernel", ORBIS(posix_pthread_join));
    LIB_FUNCTION("3kg7rT0NQIs", "libkernel", 1, "libkernel", posix_pthread_exit);
    LIB_FUNCTION("aI+OeCz8xrQ", "libkernel", 1, "libkernel", posix_pthread_self);
    LIB_FUNCTION("3PtV6p3QNX4", "libkernel", 1, "libkernel", posix_pthread_equal);
    LIB_FUNCTION("T72hz6ffq08", "libkernel", 1, "libkernel", posix_pthread_yield);
    LIB_FUNCTION("EI-5-jlq2dE", "libkernel", 1, "libkernel", posix_pthread_getthreadid_np);
    LIB_FUNCTION("1tKyG7RlMJo", "libkernel", 1, "libkernel", scePthreadGetprio);
    LIB_FUNCTION("W0Hpm2X0uPE", "libkernel", 1, "libkernel", ORBIS(posix_pthread_setprio));
    LIB_FUNCTION("6XG4B33N09g", "libkernel", 1, "libkernel", sched_yield);
    LIB_FUNCTION("HoLVWNanBBc", "libkernel", 1, "libkernel", posix_getpid);
    LIB_FUNCTION("rcrVFJsQWRY", "libkernel", 1, "libkernel", ORBIS(scePthreadGetaffinity));
    LIB_FUNCTION("bt3CTBKmGyI", "libkernel", 1, "libkernel", ORBIS(scePthreadSetaffinity));

    // User Context & Suspend/Resume
}

} // namespace Libraries::Kernel
