// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::GnmDriver {

void RegisterLib(Core::Loader::SymbolsResolver* sym);

} // namespace Libraries::GnmDriver
