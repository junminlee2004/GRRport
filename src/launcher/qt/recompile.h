// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace Core::Recompiled::Build {
struct Job;
}

namespace GrrPort::Launcher {

/// Recompile's windows, in the launcher's Qt application.
bool RecompileWindow(const Core::Recompiled::Build::Job& job);

} // namespace GrrPort::Launcher
