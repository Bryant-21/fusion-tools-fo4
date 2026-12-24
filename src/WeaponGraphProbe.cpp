#include "pch.h"

#include "WeaponGraphProbe.h"
#include "ActorLab.h"

#include "AnimEventProbe.h"
#include "AttackSelectProbe.h"
#include "DevToolsService.h"
#include "DevToolsSettings.h"
#include "GameIDs.h"

#include <RE/A/AIProcess.h>
#include <RE/B/BGSKeyword.h>
#include <RE/E/EquippedItem.h>
#include <RE/I/IKeywordFormBase.h>
#include <RE/M/MiddleHighProcessData.h>
#include <RE/P/ProcessLists.h>
#include <RE/S/SubgraphIdentifier.h>
#include <RE/T/TESNPC.h>
#include <RE/T/TESRace.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>

namespace fusiontools {
    namespace {
        // Subgraph selection happens in one place:
        //   AIProcess::RequestLoadAnimationsForWeaponChange   AE 0xcfe150
        //     -> IsWeaponAnimationChangeNecessary             AE 0xd281b0   (weapon path)
        //     -> IsDefaultAnimationChangeNecessary            AE 0xd280d0   (MT / default path)
        //          -> BGSAnimationSystemUtils::GatherAnimationSubGraph   AE 0xe134a0
        // GatherAnimationSubGraph scores keyword forms against each RACE subgraph block and writes back the winning ids.
        // OG addresses were matched by call shape, never by position: BGSAnimationSystemUtils gained five functions between
        // the builds. Each site is its function's { OG, AE } ids plus the offset into it, checked on 1.10.163, 1.11.221 and 1.11.240.
        constexpr ids::RuntimeRva kFuncGatherSubGraph{ REL::ID({ 516584, 2236384 }) };
        constexpr ids::RuntimeRva kCallGatherWeapon{ REL::ID({ 331808, 2232157 }), 0xA7, 0x8C };   // in IsWeaponAnimationChangeNecessary
        constexpr ids::RuntimeRva kCallGatherDefault{ REL::ID({ 1316225, 2232156 }), 0x6C, 0x5C };  // in IsDefaultAnimationChangeNecessary

        // Hooked at call sites, never entries: this fork's write_jmp5 decodes the five bytes already at the address as a
        // jmp rel32, which is right for an E8 site and garbage for a prologue.
        // RequestLoadAnimationsForWeaponChange early-outs at 0xcfe16e without a high process, so a fresh idle creature may
        // never take it; 3D load binds graphs through InitializeActorInstant, hence all eleven of its call sites.
        constexpr ids::RuntimeRva kFuncRequestLoadAnims{ REL::ID({ 666002, 2231758 }) };
        // OG has no RemoveAllObjectsWorn site (OG id 0): there it calls HandleItemEquip, whose site is hooked.
        constexpr ids::RuntimeRva kCallRequestLoadAnims[] = { { REL::ID({ 164912, 2229781 }), 0x93, 0x93 }, { REL::ID({ 0, 2229947 }), 0, 0x3AC } };

        constexpr ids::RuntimeRva kFuncInitActorInstant{ REL::ID({ 672857, 2236393 }) };
        constexpr ids::RuntimeRva kCallInitActorInstant[] = {
            { REL::ID({ 268378, 2192108 }), 0x322, 0x324 },   // TES::FinishLoadGame
            { REL::ID({ 254125, 2205691 }), 0x3D3, 0x393 },  // Script::ReloadAnimationGraphs
            { REL::ID({ 1399519, 2229722 }), 0x3AB, 0x3AF },  // Actor::Resurrect
            { REL::ID({ 825615, 2230455 }), 0x5D, 0x5D },  // Actor::ModifyInitialAnimationStateImpl
            { REL::ID({ 129904, 2231227 }), 0x2F4, 0x36E },  // Actor::StopInteractingQuick
            { REL::ID({ 903402, 2231537 }), 0x19C, 0x1CE },  // AIProcess::InitActorAnimPose
            { REL::ID({ 920947, 2231749 }), 0xCD, 0xCF },  // AIProcess::LoadInstantInteractionAnimations
            { REL::ID({ 468342, 2231750 }), 0x10E, 0x113 },  // AIProcess::PerformInstantInteractionAnimationIfQueued
            { REL::ID({ 746423, 2232917 }), 0x44C, 0x4CA },  // PlayerCharacter::FastTravel
            { REL::ID({ 1209774, 2233239 }), 0x726, 0x375 },  // PlayerCharacter::SwitchBehaviorGraph
            { REL::ID({ 724919, 2236394 }), 0x7C, 0x142 },  // BGSAnimationSystemUtils::CheckActorAfterLoadAndInitializeIfNecessary
        };

        // Only bystanders are capped: one cell load fires InitializeActorInstant for every actor in it.
        constexpr std::uint32_t kMaxBystanderLines = 40;
        std::atomic_uint32_t g_bystanderLines{ 0 };

        bool BystanderBudget()
        {
            return g_bystanderLines.fetch_add(1, std::memory_order_relaxed) < kMaxBystanderLines;
        }

        // BGSAnimationSubGraphDataSingleton::Role. The low 16 bits of the RACE record's SRAF
        // bitfield; bit 16 is the first-person flag and is not part of this enum.
        const char* RoleName(std::uint32_t a_role)
        {
            switch (a_role) {
            case 0: return "MT";
            case 1: return "WEAPON";
            case 2: return "FURNITURE";
            case 3: return "IDLE";
            case 4: return "PIPBOY";
            default: return "?";
            }
        }

        using GatherFn = void (*)(
            const RE::Actor*,
            const std::uint32_t*,
            const RE::BSScrapArray<const RE::IKeywordFormBase*>*,
            RE::BSTSmallArray<RE::SubgraphIdentifier, 2>*);

        // Both return bool; the caller branches on al.
        using RequestFn = bool (*)(void*, RE::Actor*);
        using InitActorFn = bool (*)(RE::Actor*, bool);

        std::atomic<std::uintptr_t> g_origWeapon{ 0 };
        std::atomic<std::uintptr_t> g_origDefault{ 0 };
        std::atomic<std::uintptr_t> g_origRequest{ 0 };
        std::atomic<std::uintptr_t> g_origInitActor{ 0 };

        const RE::EquippedItem* EquippedWeaponItem(const RE::Actor* a_actor);
        const RE::TESForm* EquippedWeapon(const RE::Actor* a_actor);

        // The engine keeps no id -> name mapping and TESRace hides the SGNM/SAPT blocks, so names come from
        // F4SE/Plugins/FusionTools_SubgraphIDs.tsv, generated by decode_subgraph_ids.py --emit-table with the pipeline's hash.
        std::unordered_map<std::uint64_t, std::string> g_subgraphNames;

        void ReadSubgraphNames();

        void LoadSubgraphNames()
        {
            static std::once_flag once;
            std::call_once(once, [] {
                ReadSubgraphNames();
            });
        }

        void ReadSubgraphNames()
        {
            const auto path = std::filesystem::path(
                REX::FModule::GetExecutingModule().GetFileName()).parent_path() /
                "Data" / "F4SE" / "Plugins" / "FusionTools_SubgraphIDs.tsv";
            std::ifstream file{ path };
            if (!file) {
                REX::WARN("WeaponGraph no subgraph name table at {} - ids will log unresolved",
                    path.string());
                return;
            }
            std::string line;
            while (std::getline(file, line)) {
                if (line.empty() || line.front() == '#') {
                    continue;
                }
                const auto tab = line.find('\t');
                if (tab == std::string::npos) {
                    continue;
                }
                try {
                    g_subgraphNames.emplace(std::stoull(line.substr(0, tab)), line.substr(tab + 1));
                } catch (const std::exception&) {
                    // A malformed row costs that one id its name, not the whole table.
                }
            }
            REX::INFO("WeaponGraph loaded {} subgraph names from {}",
                g_subgraphNames.size(), path.filename().string());
        }

        void DumpSubgraphArray(
            const char* a_label,
            const RE::BSTSmallArray<RE::SubgraphIdentifier, 2>& a_ids)
        {
            const auto count = a_ids.size();
            if (count == 0) {
                REX::INFO("WeaponGraph   {} = <none>", a_label);
                return;
            }
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto id = a_ids[i].identifier;
                const auto it = g_subgraphNames.find(id);
                if (it != g_subgraphNames.end()) {
                    // Tabs from the table become spaces so one subgraph stays one log line.
                    auto text = it->second;
                    std::replace(text.begin(), text.end(), '\t', ' ');
                    REX::INFO("WeaponGraph   {}[{}] = {}", a_label, i, text);
                } else {
                    // Not a block of any watched race: the actor animated from a graph its own race never declared.
                    REX::INFO(
                        "WeaponGraph   {}[{}] = <UNKNOWN - not a block of any watched race>",
                        a_label, i);
                }
                // Decimal too: emitted AnimTextData files are named by the decimal id.
                REX::INFO("WeaponGraph   {}     id={:#018x} decimal={}", a_label, id, id);
            }
        }

        // Read off middleHigh, the engine's own storage: GatherAnimationSubGraph runs only while a weapon change is
        // evaluated, so a settled actor never fires the hook again.
        void ReportLiveSubgraphs(const RE::Actor* a_actor)
        {
            if (!a_actor || !a_actor->currentProcess) {
                return;
            }
            auto* middleHigh = a_actor->currentProcess->middleHigh;
            if (!middleHigh) {
                REX::INFO("WeaponGraph   <no middleHigh - actor not in high process yet>");
                return;
            }
            DumpSubgraphArray("currentDefault  ", middleHigh->currentDefaultSubGraphID);
            DumpSubgraphArray("currentWeapon   ", middleHigh->currentWeaponSubGraphID);
            DumpSubgraphArray("requestedWeapon ", middleHigh->requestedWeaponSubGraphID);
        }

        bool IsOfInterest(const RE::Actor* a_actor, std::uint32_t a_raceId, std::uint32_t a_baseId)
        {
            const auto pinnedBase = AnimEventProbe::WatchedBaseFormID();
            if (pinnedBase != 0 && a_baseId == pinnedBase) {
                return true;
            }
            if (a_actor->GetFormID() == AnimEventProbe::WatchedFormID()) {
                return true;
            }
            return AttackSelectProbe::IsWatchedRace(a_raceId);
        }

        // Traces every actor that gets here, not just the reported ones. Bystanders are capped; the pinned spawn never is.
        void TraceActor(const char* a_where, const RE::Actor* a_actor)
        {
            if (!DevToolsSettings::Get().LogWeaponGraphs()) {
                return;
            }
            if (!a_actor) {
                return;
            }
            const auto* race = a_actor->race;
            const auto* base = a_actor->GetObjectReference();
            const std::uint32_t raceId = race ? race->GetFormID() : 0;
            const std::uint32_t baseId = base ? base->GetFormID() : 0;

            const bool interesting = IsOfInterest(a_actor, raceId, baseId);
            if (!interesting && !BystanderBudget()) {
                return;
            }

            const auto* weapon = EquippedWeapon(a_actor);
            REX::INFO(
                "WeaponGraph TRACE {} {} actor=[{:08X}] base=[{:08X}] race=[{:08X}] weapon=[{:08X}]",
                a_where, interesting ? "*PINNED*" : "bystander",
                a_actor->GetFormID(), baseId, raceId, weapon ? weapon->GetFormID() : 0);

            // Pinned or watched actor only: this writes several lines each.
            if (interesting) {
                const auto* item = EquippedWeaponItem(a_actor);
                const auto* equippedWeapon = weapon ? weapon->As<RE::TESObjectWEAP>() : nullptr;
                if (equippedWeapon) {
                    const auto* data = item && item->item.instanceData ?
                        static_cast<const RE::TESObjectWEAP::InstanceData*>(item->item.instanceData.get()) :
                        &equippedWeapon->weaponData;
                    REX::INFO("WeaponData actor=[{:08X}] weapon=[{:08X}] instance={} range={:.1f}/{:.1f} baseRange={:.1f}/{:.1f} attackSeconds={:.3f} delay={:.3f} boltAction={}",
                        a_actor->GetFormID(), equippedWeapon->GetFormID(),
                        item && item->item.instanceData != nullptr, data->minRange, data->maxRange,
                        equippedWeapon->weaponData.minRange, equippedWeapon->weaponData.maxRange,
                        data->attackSeconds, data->attackDelaySec, data->flags.any(RE::WEAPON_FLAGS::kBoltAction));
                }
                ReportLiveSubgraphs(a_actor);
            }
        }

        // A polled predicate that runs for every loaded actor on combat updates: log only when its answer changes.
        std::mutex g_seenLock;
        std::unordered_map<std::uint32_t, std::uint64_t> g_lastSignature;

        std::uint64_t Signature(std::uint32_t a_role, const RE::BSTSmallArray<RE::SubgraphIdentifier, 2>* a_ids)
        {
            std::uint64_t sig = 0x9E3779B97F4A7C15ull ^ a_role;
            if (a_ids) {
                for (std::uint32_t i = 0; i < a_ids->size(); ++i) {
                    sig = sig * 0x100000001B3ull ^ (*a_ids)[i].identifier;
                }
            }
            return sig;
        }

        // The equipped weapon supplies the keywords the blocks are scored against.
        const RE::EquippedItem* EquippedWeaponItem(const RE::Actor* a_actor)
        {
            if (!a_actor || !a_actor->currentProcess) {
                return nullptr;
            }
            const auto* middleHigh = a_actor->currentProcess->middleHigh;
            if (!middleHigh) {
                return nullptr;
            }
            for (const auto& equipped : middleHigh->equippedItems) {
                const auto* object = equipped.item.object;
                if (object && object->GetFormType() == RE::ENUM_FORM_ID::kWEAP) {
                    return &equipped;
                }
            }
            return nullptr;
        }

        const RE::TESForm* EquippedWeapon(const RE::Actor* a_actor)
        {
            const auto* item = EquippedWeaponItem(a_actor);
            return item ? item->item.object : nullptr;
        }

        // Instance data, not nullptr: a converted weapon keeps most of its keywords on OMODs.
        void ReportScoredKeywords(
            const RE::BSScrapArray<const RE::IKeywordFormBase*>* a_keywords,
            const RE::TBO_InstanceData* a_instance)
        {
            if (!a_keywords) {
                return;
            }
            for (std::uint32_t i = 0; i < a_keywords->size(); ++i) {
                const auto* form = (*a_keywords)[i];
                if (!form) {
                    continue;
                }
                RE::BSScrapArray<const RE::BGSKeyword*> keywords;
                form->CollectAllKeywords(keywords, a_instance);
                if (keywords.empty()) {
                    REX::INFO("WeaponGraph   kw[{}] <none collected>", i);
                    continue;
                }
                for (std::uint32_t k = 0; k < keywords.size(); ++k) {
                    const auto* keyword = keywords[k];
                    if (!keyword) {
                        continue;
                    }
                    REX::INFO(
                        "WeaponGraph   kw[{}.{}] [{:08X}] {}",
                        i, k, keyword->GetFormID(), DevToolsService::LookupEditorID(keyword));
                }
            }
        }

        void Report(
            const char* a_path,
            const RE::Actor* a_actor,
            const std::uint32_t* a_role,
            const RE::BSScrapArray<const RE::IKeywordFormBase*>* a_keywords,
            RE::BSTSmallArray<RE::SubgraphIdentifier, 2>* a_ids)
        {
            if (!a_actor) {
                return;
            }
            if (ActorLab::IsRecording(a_actor->GetFormID())) {
                nlohmann::json decision{{"path", a_path}, {"role", a_role ? RoleName(*a_role) : "Unknown"},
                    {"selected", nlohmann::json::array()}, {"keywords", nlohmann::json::array()}};
                if (a_ids) for (const auto& id : *a_ids) decision["selected"].push_back(std::format("{:016X}", id.identifier));
                const auto* equipped = EquippedWeaponItem(a_actor);
                if (a_keywords) for (const auto* form : *a_keywords) {
                    if (!form) continue;
                    RE::BSScrapArray<const RE::BGSKeyword*> keywords;
                    form->CollectAllKeywords(keywords, equipped ? equipped->item.instanceData.get() : nullptr);
                    for (const auto* keyword : keywords) if (keyword)
                        decision["keywords"].push_back({{"formID", std::format("{:08X}", keyword->GetFormID())},
                            {"editorID", DevToolsService::LookupEditorID(keyword)}});
                }
                ActorLab::Record(a_actor->GetFormID(), "Subgraph selection", std::move(decision));
            }
            // Checked per call so the panel can toggle the probe mid-session.
            if (!DevToolsSettings::Get().LogWeaponGraphs()) {
                return;
            }
            const auto* race = a_actor->race;
            const auto* base = a_actor->GetObjectReference();  // pin stores what went to placeatme
            const std::uint32_t raceId = race ? race->GetFormID() : 0;
            const auto actorId = a_actor->GetFormID();

            if (!IsOfInterest(a_actor, raceId, base ? base->GetFormID() : 0)) {
                return;
            }

            const std::uint32_t role = a_role ? *a_role : 0xFFFFFFFF;
            const auto sig = Signature(role, a_ids);
            {
                std::scoped_lock lock{ g_seenLock };
                auto [it, inserted] = g_lastSignature.try_emplace(actorId, sig);
                if (!inserted) {
                    if (it->second == sig) {
                        return;
                    }
                    it->second = sig;
                }
            }

            const auto* item = EquippedWeaponItem(a_actor);
            const auto* weapon = item ? item->item.object : nullptr;
            const std::uint32_t count = a_ids ? a_ids->size() : 0;
            REX::INFO(
                "WeaponGraph {} actor=[{:08X}] race=[{:08X}] weapon=[{:08X}] role={} ({}) "
                "keywordForms={} -> {} subgraph(s)",
                a_path, actorId, raceId, weapon ? weapon->GetFormID() : 0, role, RoleName(role),
                a_keywords ? a_keywords->size() : 0, count);

            // Before the empty-result early-out, since that case needs the offered keywords most.
            ReportScoredKeywords(a_keywords, item ? item->item.instanceData.get() : nullptr);

            if (count == 0) {
                REX::INFO("WeaponGraph   NO SUBGRAPH RESOLVED for role {}", RoleName(role));
                return;
            }
            for (std::uint32_t i = 0; i < count; ++i) {
                // Decimal too: emitted AnimTextData files are named <bucket>/<decimal>.txt.
                const auto id = (*a_ids)[i].identifier;
                REX::INFO("WeaponGraph   [{}] subgraph={:#018x}  decimal={}", i, id, id);
            }
        }

        void GatherWeaponHook(
            const RE::Actor* a_actor,
            const std::uint32_t* a_role,
            const RE::BSScrapArray<const RE::IKeywordFormBase*>* a_keywords,
            RE::BSTSmallArray<RE::SubgraphIdentifier, 2>* a_ids)
        {
            TraceActor("gather/weapon ", a_actor);
            if (auto original = reinterpret_cast<GatherFn>(g_origWeapon.load(std::memory_order_relaxed))) {
                original(a_actor, a_role, a_keywords, a_ids);
            }
            Report("[weapon] ", a_actor, a_role, a_keywords, a_ids);
        }

        void GatherDefaultHook(
            const RE::Actor* a_actor,
            const std::uint32_t* a_role,
            const RE::BSScrapArray<const RE::IKeywordFormBase*>* a_keywords,
            RE::BSTSmallArray<RE::SubgraphIdentifier, 2>* a_ids)
        {
            TraceActor("gather/default", a_actor);
            if (auto original = reinterpret_cast<GatherFn>(g_origDefault.load(std::memory_order_relaxed))) {
                original(a_actor, a_role, a_keywords, a_ids);
            }
            Report("[default]", a_actor, a_role, a_keywords, a_ids);
        }

        // Trace after the original runs, because the call fills the arrays.
        bool RequestHook(void* a_process, RE::Actor* a_actor)
        {
            auto original = reinterpret_cast<RequestFn>(g_origRequest.load(std::memory_order_relaxed));
            const bool result = original ? original(a_process, a_actor) : false;
            TraceActor("weaponChange  ", a_actor);
            return result;
        }

        bool InitActorHook(RE::Actor* a_actor, bool a_update3D)
        {
            auto original = reinterpret_cast<InitActorFn>(g_origInitActor.load(std::memory_order_relaxed));
            const bool result = original ? original(a_actor, a_update3D) : false;
            TraceActor("initActor     ", a_actor);
            return result;
        }

        // Refuses on any mismatch, like AttackSelectProbe's HookCallSite: it checks the E8 encoding and its target first.
        bool HookCallSite(
            std::uintptr_t a_callRVA,
            std::uintptr_t a_expectedTargetRVA,
            void* a_hook,
            std::atomic<std::uintptr_t>& a_original,
            const char* a_label)
        {
            const auto base = REX::FModule::GetExecutingModule().GetBaseAddress();
            const auto site = base + a_callRVA;

            const auto opcode = *reinterpret_cast<const std::uint8_t*>(site);
            if (opcode != 0xE8) {
                REX::ERROR("WeaponGraph REFUSING {} - RVA {:#x} holds {:#04x}, expected E8 (call rel32)",
                    a_label, a_callRVA, opcode);
                return false;
            }

            std::int32_t rel = 0;
            std::memcpy(&rel, reinterpret_cast<const void*>(site + 1), sizeof(rel));
            const auto targetRVA = a_callRVA + 5 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(rel));
            if (targetRVA != a_expectedTargetRVA) {
                REX::ERROR(
                    "WeaponGraph REFUSING {} - call at RVA {:#x} targets {:#x}, measured {:#x}. "
                    "This is not the runtime these addresses were measured on.",
                    a_label, a_callRVA, targetRVA, a_expectedTargetRVA);
                return false;
            }

            // Stored before the call is patched: the probe can be installed mid-game, and the hook skips a null original.
            a_original.store(base + targetRVA, std::memory_order_relaxed);
            REL::GetTrampoline().write_call<5>(site, reinterpret_cast<std::uintptr_t>(a_hook));
            REX::INFO("WeaponGraph hooked {} (call at RVA {:#x} -> {:#x})", a_label, a_callRVA, targetRVA);
            return true;
        }
    }

    void WeaponGraphProbe::ApplyPumpShotgunRangeProbe()
    {
        if (!DevToolsSettings::Get().PumpShotgunRangeProbe()) {
            return;
        }
        auto* handler = RE::TESDataHandler::GetSingleton();
        auto* lists = RE::ProcessLists::GetSingleton();
        if (!handler || !lists) {
            return;
        }
        const auto* pump = handler->LookupForm<RE::TESObjectWEAP>(0x12DBB3, "SeventySix.esm");
        const auto* race = handler->LookupForm<RE::TESRace>(0x12E6B, "SeventySix.esm");
        const auto* control = handler->LookupForm<RE::TESObjectWEAP>(0x14831C, "Fallout4.esm");
        if (!pump || !race || !control || control->weaponData.minRange <= 0.0f ||
            control->weaponData.maxRange < control->weaponData.minRange) {
            return;
        }

        // After OMODs have produced instance data: changing the base first let barrel deltas push ranges negative.
        for (const auto& handle : lists->highActorHandles) {
            const auto actor = handle.get();
            if (!actor || actor->race != race) {
                continue;
            }
            const auto* item = EquippedWeaponItem(actor.get());
            if (!item || item->item.object != pump || !item->item.instanceData) {
                continue;
            }
            auto* data = static_cast<RE::TESObjectWEAP::InstanceData*>(item->item.instanceData.get());
            if (data == &pump->weaponData ||
                (data->minRange == control->weaponData.minRange &&
                    data->maxRange == control->weaponData.maxRange)) {
                continue;
            }
            const auto oldMin = data->minRange;
            const auto oldMax = data->maxRange;
            data->minRange = control->weaponData.minRange;
            data->maxRange = control->weaponData.maxRange;
            REX::INFO("PumpRangeProbe applied actor=[{:08X}] weapon=[{:08X}] instance={:p} effective range {:.1f}/{:.1f} -> {:.1f}/{:.1f} baseRange={:.1f}/{:.1f} attackSeconds={:.3f} delay={:.3f} boltAction={}",
                actor->GetFormID(), pump->GetFormID(), static_cast<void*>(data), oldMin, oldMax,
                data->minRange, data->maxRange, pump->weaponData.minRange, pump->weaponData.maxRange,
                data->attackSeconds, data->attackDelaySec, data->flags.any(RE::WEAPON_FLAGS::kBoltAction));
        }
    }

    nlohmann::json WeaponGraphProbe::Snapshot(const RE::Actor* actor)
    {
        LoadSubgraphNames();
        nlohmann::json result{{"graphs", nlohmann::json::array()},
            {"selectionCaptureSupported", g_origWeapon.load(std::memory_order_relaxed) != 0}};
        if (!actor || !actor->currentProcess || !actor->currentProcess->middleHigh) {
            result["message"] = "Live subgraphs require an actor in high process";
            return result;
        }
        const auto* process = actor->currentProcess->middleHigh;
        const auto append = [&](const char* role, const auto& ids) {
            for (const auto& entry : ids) {
                const auto found = g_subgraphNames.find(entry.identifier);
                result["graphs"].push_back({{"role", role}, {"id", std::format("{:016X}", entry.identifier)},
                    {"decimalID", std::to_string(entry.identifier)},
                    {"description", found == g_subgraphNames.end() ? "Unresolved — no matching subgraph metadata" : found->second}});
            }
        };
        append("Current default", process->currentDefaultSubGraphID);
        append("Current weapon", process->currentWeaponSubGraphID);
        append("Requested weapon", process->requestedWeaponSubGraphID);
        if (actor->race) {
            result["behaviorProjects"] = {actor->race->behaviorGraphProjectName[0].c_str(), actor->race->behaviorGraphProjectName[1].c_str()};
            result["rootBehaviors"] = {actor->race->rootBehaviorGraphName[0].c_str(), actor->race->rootBehaviorGraphName[1].c_str()};
        }
        return result;
    }

    void WeaponGraphProbe::Install()
    {
        if (g_origWeapon.load(std::memory_order_relaxed) != 0) {
            return;
        }

        if (!ids::CallSitesMeasured()) {
            REX::INFO("WeaponGraph probe disabled on runtime {}; call-site hooks need OG 1.10.163, NG 1.10.984 or AE 1.11.221+",
                REX::FModule::GetExecutingModule().GetFileVersion().string());
            return;
        }

        // Trampoline::create replaces the block and VirtualFrees the old one, which AttackSelectProbe's hooks may jump
        // through: reuse it, and allocate only when this probe runs alone.
        if (REL::GetTrampoline().empty()) {
            REL::GetTrampoline().create(1024);
        }

        LoadSubgraphNames();

        HookCallSite(kCallGatherWeapon, kFuncGatherSubGraph,
            reinterpret_cast<void*>(&GatherWeaponHook), g_origWeapon,
            "GatherAnimationSubGraph (weapon path)");
        HookCallSite(kCallGatherDefault, kFuncGatherSubGraph,
            reinterpret_cast<void*>(&GatherDefaultHook), g_origDefault,
            "GatherAnimationSubGraph (default path)");

        // Every site of a function shares one original: write_call5 returns the call's existing
        // target, which is the same address at each of them.
        for (const auto site : kCallRequestLoadAnims) {
            if (site == 0) {
                continue;
            }
            HookCallSite(site, kFuncRequestLoadAnims,
                reinterpret_cast<void*>(&RequestHook), g_origRequest,
                "AIProcess::RequestLoadAnimationsForWeaponChange");
        }
        for (const auto site : kCallInitActorInstant) {
            HookCallSite(site, kFuncInitActorInstant,
                reinterpret_cast<void*>(&InitActorHook), g_origInitActor,
                "BGSAnimationSystemUtils::InitializeActorInstant");
        }

        REX::INFO(
            "WeaponGraph probe installed (pinned actors always traced; {} bystander lines)",
            kMaxBystanderLines);
    }
}
