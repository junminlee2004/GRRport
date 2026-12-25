// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <span>
#include <thread>
#include <magic_enum/magic_enum.hpp>

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/file_sys/fs.h"
#include "core/libraries/kernel/equeue.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/kernel/posix_error.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/libs.h"
#include "core/net/guest_net.h"

namespace Libraries::Kernel {

extern boost::asio::io_context io_context;
extern void KernelSignalRequest();

static std::unordered_map<s32, EqueueInternal*> kqueues;

EqueueInternal* GetEqueue(OrbisKernelEqueue eq) {
    if (!kqueues.contains(eq)) {
        return nullptr;
    }
    return kqueues[eq];
}

static void HrTimerCallback(OrbisKernelEqueue eq, const OrbisKernelEvent& kevent) {
    if (kqueues.contains(eq)) {
        kqueues[eq]->TriggerEvent(kevent.ident, OrbisKernelEvent::Filter::HrTimer, kevent.udata);
    }
}

static void TimerCallback(OrbisKernelEqueue eq, const OrbisKernelEvent& kevent) {
    if (kqueues.contains(eq) && kqueues[eq]->EventExists(kevent.ident, kevent.filter)) {
        kqueues[eq]->TriggerEvent(kevent.ident, OrbisKernelEvent::Filter::Timer, kevent.udata);
        if (!(kevent.flags & OrbisKernelEvent::Flags::OneShot)) {
            // Reschedule the event for its next period.
            kqueues[eq]->ScheduleEvent(kevent.ident, kevent.filter, TimerCallback);
        }
    }
}

// Events are uniquely identified by id and filter.
bool EqueueInternal::AddEvent(EqueueEvent& event) {
    // Save id and filter before event is moved into m_events.
    const u64 id = event.event.ident;
    const auto filter = event.event.filter;

    {
        std::scoped_lock lock{m_mutex};

        // Calculate timer interval
        event.time_added = std::chrono::steady_clock::now();
        if (event.event.filter == OrbisKernelEvent::Filter::Timer) {
            // Set timer interval, this is stored in milliseconds for timers.
            event.timer_interval = std::chrono::milliseconds(event.event.data);
        } else if (event.event.filter == OrbisKernelEvent::Filter::HrTimer) {
            // Retrieve inputted time, this is stored in the bintime format.
            OrbisKernelBintime* time = reinterpret_cast<OrbisKernelBintime*>(event.event.data);

            // Convert the bintime format to a timespec.
            OrbisKernelTimespec ts;
            ts.tv_sec = time->sec;
            ts.tv_nsec = (1000000000 * (time->frac >> 32)) >> 32;

            // Then use the timespec to set the timer interval.
            event.timer_interval = std::chrono::nanoseconds(ts.tv_nsec + ts.tv_sec * 1000000000);
        }

        // Clear input data from event for non-I/O filters.
        if (event.event.filter != OrbisKernelEvent::Filter::Read &&
            event.event.filter != OrbisKernelEvent::Filter::Write &&
            event.event.filter != OrbisKernelEvent::Filter::Vnode) {
            event.event.data = 0;
        }

        // Remove add flag from event
        event.event.flags &= ~OrbisKernelEvent::Flags::Add;

        // Clear flag is appended to most event types internally.
        if (event.event.filter != OrbisKernelEvent::Filter::User &&
            event.event.filter != OrbisKernelEvent::Filter::Read &&
            event.event.filter != OrbisKernelEvent::Filter::Write &&
            event.event.filter != OrbisKernelEvent::Filter::Vnode) {
            event.event.flags |= OrbisKernelEvent::Flags::Clear;
        }

        // First, check if there's already an event with the same id and filter.
        const auto& find_it = std::ranges::find_if(m_events, [id, filter](auto& ev) {
            return ev.event.ident == id && ev.event.filter == filter;
        });
        // If there is a duplicate event, we need to update that instead.
        if (find_it != m_events.cend()) {
            auto& old_event = *find_it;
            old_event.timer_interval = event.timer_interval;
            old_event.event.udata = event.event.udata;
            old_event.event.flags = event.event.flags;
            old_event.event.fflags = event.event.fflags;
            old_event.event.data = event.event.data;
            CheckIoEvent(old_event);
            if (old_event.IsTriggered()) {
                m_cond.notify_one();
            }
            return true;
        }

        // For I/O filters, evaluate initial readiness immediately.
        CheckIoEvent(event);

        const bool is_triggered = event.IsTriggered();
        m_events.emplace_back(std::move(event));

        if (is_triggered) {
            m_cond.notify_one();
        }
    }

    // Schedule callbacks for timer events
    if (filter == OrbisKernelEvent::Filter::Timer) {
        return this->ScheduleEvent(id, OrbisKernelEvent::Filter::Timer, TimerCallback);
    } else if (filter == OrbisKernelEvent::Filter::HrTimer) {
        return this->ScheduleEvent(id, OrbisKernelEvent::Filter::HrTimer, HrTimerCallback);
    }

    return true;
}

bool EqueueInternal::ScheduleEvent(u64 id, s16 filter,
                                   void (*callback)(OrbisKernelEqueue, const OrbisKernelEvent&)) {
    std::scoped_lock lock{m_mutex};

    const auto& it = std::ranges::find_if(m_events, [id, filter](auto& ev) {
        return ev.event.ident == id && ev.event.filter == filter;
    });
    if (it == m_events.cend()) {
        return false;
    }

    const auto& event = *it;
    ASSERT(event.event.filter == OrbisKernelEvent::Filter::Timer ||
           event.event.filter == OrbisKernelEvent::Filter::HrTimer);

    if (!it->timer) {
        it->timer = std::make_unique<boost::asio::steady_timer>(io_context, event.timer_interval);
    } else {
        // If the timer already exists we are scheduling a reoccurrence after the next period.
        // Set the expiration time to the previous occurrence plus the period.
        it->timer->expires_at(it->timer->expiry() + event.timer_interval);
    }

    it->timer->async_wait(
        [this, event_data = event.event, callback](const boost::system::error_code& ec) {
            if (ec) {
                if (ec != boost::system::errc::operation_canceled) {
                    LOG_ERROR(Kernel_Event, "Timer callback error: {}", ec.message());
                } else {
                    // Timer was cancelled (removed) before it triggered
                    LOG_DEBUG(Kernel_Event, "Timer cancelled");
                }
                return;
            }
            callback(this->m_handle, event_data);
        });
    KernelSignalRequest();

    return true;
}

bool EqueueInternal::RemoveEvent(u64 id, s16 filter) {
    bool has_found = false;
    std::scoped_lock lock{m_mutex};

    const auto& it = std::ranges::find_if(m_events, [id, filter](auto& ev) {
        return ev.event.ident == id && ev.event.filter == filter;
    });
    if (it != m_events.cend()) {
        m_events.erase(it);
        has_found = true;
    }
    return has_found;
}

int EqueueInternal::WaitForEvents(OrbisKernelEvent* ev, int num, const OrbisKernelUseconds* timo) {
    if (timo != nullptr && *timo == 0) {
        // Effectively acts as a poll; only events that have already
        // arrived at the time of this function call can be received
        std::scoped_lock lock{m_mutex};
        return GetTriggeredEvents(ev, num);
    }
    const auto micros = timo ? *timo : 0u;

    int count = 0;

    std::unique_lock lock{m_mutex};
    if (micros == 0) {
        // Wait indefinitely for events
        if (HasPendingIoEvents()) {
            while ((count = GetTriggeredEvents(ev, num)) == 0) {
                m_cond.wait_for(lock, std::chrono::milliseconds(10));
            }
        } else {
            m_cond.wait(lock, [&] {
                count = GetTriggeredEvents(ev, num);
                return count > 0;
            });
        }
    } else {
        // Wait up until the timeout value
        if (HasPendingIoEvents()) {
            const auto deadline =
                std::chrono::steady_clock::now() + std::chrono::microseconds(micros);
            while ((count = GetTriggeredEvents(ev, num)) == 0 &&
                   std::chrono::steady_clock::now() < deadline) {
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now());
                const auto slice = std::clamp(remaining, std::chrono::milliseconds(1),
                                              std::chrono::milliseconds(10));
                m_cond.wait_for(lock, slice);
            }
        } else {
            m_cond.wait_for(lock, std::chrono::microseconds(micros), [&] {
                count = GetTriggeredEvents(ev, num);
                return count > 0;
            });
        }
    }

    return count;
}

bool EqueueInternal::TriggerEvent(u64 ident, s16 filter, void* trigger_data) {
    bool has_found = false;
    {
        std::scoped_lock lock{m_mutex};
        for (auto& event : m_events) {
            if (event.event.ident == ident && event.event.filter == filter) {
                if (filter == OrbisKernelEvent::Filter::VideoOut) {
                    event.TriggerDisplay(trigger_data);
                } else if (filter == OrbisKernelEvent::Filter::User) {
                    event.TriggerUser(trigger_data);
                } else if (filter == OrbisKernelEvent::Filter::Timer ||
                           filter == OrbisKernelEvent::Filter::HrTimer) {
                    event.TriggerTimer();
                } else {
                    event.Trigger(trigger_data);
                }
                has_found = true;
            }
        }
    }
    m_cond.notify_one();
    return has_found;
}

int EqueueInternal::GetTriggeredEvents(OrbisKernelEvent* ev, int num) {
    int count = 0;
    for (auto it = m_events.begin(); it != m_events.end();) {
        CheckIoEvent(*it);

        if (it->IsTriggered()) {
            ev[count++] = it->event;
            if (it->event.flags & OrbisKernelEvent::Flags::Clear) {
                it->Clear();
            }
            if (it->event.flags & OrbisKernelEvent::Flags::OneShot) {
                it = m_events.erase(it);
            } else {
                ++it;
            }

            if (count == num) {
                break;
            }
        } else {
            ++it;
        }
    }

    return count;
}

bool EqueueInternal::CheckIoEvent(EqueueEvent& ev) {
    const auto filter = ev.event.filter;
    if (filter != OrbisKernelEvent::Filter::Read && filter != OrbisKernelEvent::Filter::Write &&
        filter != OrbisKernelEvent::Filter::Vnode) {
        return ev.IsTriggered();
    }

    auto* handles = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = handles->GetFile(static_cast<s32>(ev.event.ident));
    if (!file) {
        ev.TriggerIo(ORBIS_KERNEL_ERROR_EBADF, 0, OrbisKernelEvent::Flags::Error);
        return true;
    }

    if (filter == OrbisKernelEvent::Filter::Read) {
        if (file->type == Core::FileSys::FileType::Regular) {
            if (file->handle) {
                const u64 file_size = file->handle->Size();
                const u64 current_pos = file->handle->Tell();
                if (current_pos < file_size) {
                    ev.TriggerIo(file_size - current_pos);
                } else {
                    ev.TriggerIo(0, 0, OrbisKernelEvent::Flags::Eof);
                }
                return true;
            }
        } else if (file->type == Core::FileSys::FileType::Socket) {
            const auto readable = Core::Net::SocketBytesReadable(static_cast<s32>(ev.event.ident));
            if (readable.error == Core::Net::Host::Error::Ok && readable.value > 0) {
                ev.TriggerIo(static_cast<u64>(readable.value));
                return true;
            }

            Core::Net::SelectEntry entry{
                .id = static_cast<s32>(ev.event.ident),
                .interest = Core::Net::Host::EvIn,
                .ready = 0,
            };
            const auto sel = Core::Net::SocketSelect(std::span(&entry, 1), 0);
            if (sel.error == Core::Net::Host::Error::BadF) {
                ev.TriggerIo(ORBIS_KERNEL_ERROR_EBADF, 0, OrbisKernelEvent::Flags::Error);
                return true;
            }
            if (sel.error == Core::Net::Host::Error::Ok && (entry.ready & Core::Net::Host::EvIn)) {
                const u16 eof_flag =
                    (readable.error == Core::Net::Host::Error::Ok && readable.value == 0)
                        ? OrbisKernelEvent::Flags::Eof
                        : 0;
                ev.TriggerIo(readable.error == Core::Net::Host::Error::Ok
                                 ? static_cast<u64>(readable.value)
                                 : 1,
                             0, eof_flag);
                return true;
            }
        }
    } else if (filter == OrbisKernelEvent::Filter::Write) {
        if (file->type == Core::FileSys::FileType::Regular) {
            ev.TriggerIo(0);
            return true;
        } else if (file->type == Core::FileSys::FileType::Socket) {
            Core::Net::SelectEntry entry{
                .id = static_cast<s32>(ev.event.ident),
                .interest = Core::Net::Host::EvOut,
                .ready = 0,
            };
            const auto sel = Core::Net::SocketSelect(std::span(&entry, 1), 0);
            if (sel.error == Core::Net::Host::Error::BadF) {
                ev.TriggerIo(ORBIS_KERNEL_ERROR_EBADF, 0, OrbisKernelEvent::Flags::Error);
                return true;
            }
            if (sel.error == Core::Net::Host::Error::Ok && (entry.ready & Core::Net::Host::EvOut)) {
                ev.TriggerIo(0);
                return true;
            }
        }
    } else if (filter == OrbisKernelEvent::Filter::Vnode) {
        if (file->type == Core::FileSys::FileType::Regular) {
            ev.TriggerIo(0, ev.event.fflags);
            return true;
        }
    }

    ev.Clear();
    return false;
}

bool EqueueInternal::HasPendingIoEvents() {
    return std::ranges::any_of(m_events, [](const auto& e) {
        return (e.event.filter == OrbisKernelEvent::Filter::Read ||
                e.event.filter == OrbisKernelEvent::Filter::Write);
    });
}

bool EqueueInternal::EventExists(u64 id, s16 filter) {
    std::scoped_lock lock{m_mutex};

    const auto& it = std::ranges::find_if(m_events, [id, filter](auto& ev) {
        return ev.event.ident == id && ev.event.filter == filter;
    });

    return it != m_events.cend();
}

int PS4_SYSV_ABI sceKernelCreateEqueue(OrbisKernelEqueue* eq, const char* name) {
    if (eq == nullptr) {
        LOG_ERROR(Kernel_Event, "Event queue is null!");
        return ORBIS_KERNEL_ERROR_EINVAL;
    }

    if (name == nullptr) {
        LOG_ERROR(Kernel_Event, "Event queue name is null!");
        return ORBIS_KERNEL_ERROR_EINVAL;
    }

    // Maximum is 32 including null terminator
    static constexpr u64 MaxEventQueueNameSize = 32;
    if (std::strlen(name) > MaxEventQueueNameSize) {
        LOG_ERROR(Kernel_Event, "Event queue name exceeds 32 bytes!");
        return ORBIS_KERNEL_ERROR_ENAMETOOLONG;
    }

    LOG_INFO(Kernel_Event, "name = {}", name);

    // Reserve a file handle for the kqueue
    auto* handles = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    OrbisKernelEqueue kqueue_handle = handles->CreateHandle();
    auto* kqueue_file = handles->GetFile(kqueue_handle);
    kqueue_file->type = Core::FileSys::FileType::Equeue;

    // Create the equeue
    kqueues[kqueue_handle] = new EqueueInternal(kqueue_handle, name);
    *eq = kqueue_handle;

    return ORBIS_OK;
}

int PS4_SYSV_ABI sceKernelWaitEqueue(OrbisKernelEqueue eq, OrbisKernelEvent* ev, int num, int* out,
                                     OrbisKernelUseconds* timo) {
    if (!kqueues.contains(eq)) {
        return ORBIS_KERNEL_ERROR_EBADF;
    }

    auto& equeue = kqueues[eq];

    LOG_TRACE(Kernel_Event, "equeue = {} num = {}", equeue->GetName(), num);

    if (ev == nullptr) {
        return ORBIS_KERNEL_ERROR_EFAULT;
    }

    if (num < 1) {
        *out = 0;
        return ORBIS_KERNEL_ERROR_EINVAL;
    }

    *out = equeue->WaitForEvents(ev, num, timo);

    if (*out == 0) {
        return ORBIS_KERNEL_ERROR_ETIMEDOUT;
    }

    return ORBIS_OK;
}

void RegisterEventQueue(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("D0OdFMjp46I", "libkernel", 1, "libkernel", sceKernelCreateEqueue);
    LIB_FUNCTION("fzyMKs9kim0", "libkernel", 1, "libkernel", sceKernelWaitEqueue);
}

} // namespace Libraries::Kernel
