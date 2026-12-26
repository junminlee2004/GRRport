//  SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
//  SPDX-License-Identifier: GPL-2.0-or-later

#include "module_list.h"

#include <imgui.h>

#include "core/debug_state.h"
#include "imgui/imgui_std.h"

using namespace ImGui;

namespace Core::Devtools::Widget {
void ModuleList::Draw() {
    SetNextWindowSize({550.0f, 600.0f}, ImGuiCond_FirstUseEver);
    if (!Begin("Module List", &open)) {
        End();
        return;
    }

    if (BeginTable("ModuleTable", 3,
                   ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_Sortable |
                       ImGuiTableFlags_RowBg)) {
        TableSetupColumn("Modulname", ImGuiTableColumnFlags_WidthStretch);
        TableHeadersRow();

        std::scoped_lock lock(modules_mutex);
        for (const auto& module : modules) {
            TableNextRow();

            TableSetColumnIndex(0);
            TextUnformatted(module.name.c_str());

            TableSetColumnIndex(1);
            TextUnformatted(module.is_sys_module ? "System Module" : "Game Module");

            TableSetColumnIndex(2);
            TextUnformatted(module.is_original ? "Original" : "Port");
        }
        EndTable();
    }

    End();
}

} // namespace Core::Devtools::Widget