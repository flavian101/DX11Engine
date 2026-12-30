#include "dxpch.h"
#include "CodeTools.h"
#include "OfferBar.h"
#include "core/Log.h"
#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        constexpr const char* kOffer = "code";

        std::string Several(size_t n, const char* one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); }

        void Explain(const std::string& text)
        {
            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) || !ImGui::BeginTooltip()) return;
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    const CodeBuild::Tools& CodeTools::Tools()
    {
        if (!m_HasTools && m_Hooks.programs)
        {
            m_HasTools = true;
            m_Tools = CodeBuild::FindTools(m_Hooks.programs());
        }
        return m_Tools;
    }

    void CodeTools::Build()
    {
        if (!m_Hooks.project || !m_Hooks.programs) return;
        m_Offers.Withdraw(kOffer);
        const std::string why = m_Build.Start(m_Hooks.project(), m_Hooks.programs(), Tools());
        if (why.empty()) { Log::Info("Code", "Building the project's code"); return; }
        Log::Warning("Code", "Not built: " + why);
        Say(why);
    }

    void CodeTools::AddCode()
    {
        const std::string project = m_Hooks.project ? m_Hooks.project() : std::string();
        const std::string why = CodeBuild::AddCode(project, Tools());
        if (!why.empty()) { Log::Warning("Code", "No code was added: " + why); Say(why); return; }
        Log::Info("Code", "Made code/GameCode.cpp: a component 'Hover' and what it does, to begin with");
        if (m_Hooks.look) m_Hooks.look();
        m_Offers.Offer(kOffer, "The project has code of its own now: code/GameCode.cpp, with a first component, Hover.",
            { { "Build it", [this] { Build(); } }, { "Open the folder", [this, project] { if (m_Hooks.openFolder) m_Hooks.openFolder(project + "/code"); } }, { "Later", {} } });
    }

    void CodeTools::Update()
    {
        if (const std::optional<CodeBuild::Result> result = m_Build.Update()) Done(*result);
    }

    void CodeTools::Done(const CodeBuild::Result& r)
    {
        if (!r.why.empty()) { Log::Error("Code", "Not built: " + r.why); Say("The code was not built: " + r.why); return; }
        if (r.stopped) { Log::Info("Code", "The build was stopped"); Say("The build was stopped"); return; }
        if (!r.ok)
        {
            Log::Info("Code", "Not built: " + Several(r.errors, "error"));
            Say("The code was not built: " + Several(r.errors, "error") + " (in the Console; a double click on one opens its file)");
            if (m_Hooks.showConsole) m_Hooks.showConsole();
            return;
        }

        const ProjectPrograms::State state = m_Hooks.look ? m_Hooks.look() : ProjectPrograms::State{};
        const std::string warnings = r.warnings ? ", with " + Several(r.warnings, "warning") : std::string();
        const std::string again = r.changedMeanwhile ? " It was changed while it was being built: build it again for the last changes." : std::string();
        Log::Info("Code", "Built" + warnings + "." + again);
        if (!state.restart) { Say("The code is built" + warnings + ": this editor has it already." + again); return; }
        if (m_Hooks.debugged && m_Hooks.debugged())
        {
            Say("The code is built" + warnings + ". Start the editor again from the debugger to have it." + again);
            return;
        }
        m_Offers.Offer(kOffer, "The code is built" + warnings + ". The editor has it after a restart, on the same scene." + again,
            { { "Restart now", [this] { if (m_Hooks.restart) m_Hooks.restart(); } }, { "Later", {} } });
    }

    void CodeTools::DrawMenu(const ProjectPrograms::State& state)
    {
        const std::string project = m_Hooks.project ? m_Hooks.project() : std::string();
        const CodeBuild::Tools& tools = Tools();

        if (IsBuilding())
        {
            if (ImGui::MenuItem("Stop building")) Stop();
        }
        else
        {
            if (ImGui::MenuItem("Build code", "Ctrl+B", false, state.hasCode && tools.Ready())) Build();
            Explain(!tools.Ready() ? tools.why : state.hasCode ? "Builds the C++ in the project's folder code/ into an editor and a game of its own. The first time takes a while."
                                                               : "The project has no code of its own: \"Add code to this project\" makes some to begin with.");
        }
        if (ImGui::MenuItem("Restart with the new code", nullptr, false, state.restart && !IsBuilding()) && m_Hooks.restart) m_Hooks.restart();
        Explain("The code is in the editor from its start: a new one opens the same scene, and this one closes.");
        ImGui::Separator();
        std::error_code ec;
        const std::filesystem::path folder = std::filesystem::path(std::u8string(project.begin(), project.end())) / "code";
        if (ImGui::MenuItem("Open the code folder", nullptr, false, std::filesystem::is_directory(folder, ec)) && m_Hooks.openFolder) m_Hooks.openFolder(project + "/code");
        if (ImGui::MenuItem("Add code to this project", nullptr, false, !state.hasCode && tools.Ready())) AddCode();
        Explain(!tools.Ready() ? tools.why : state.hasCode ? "It has some already." : "Writes code/GameCode.cpp: a component and what it does, to begin with.");
    }
}
