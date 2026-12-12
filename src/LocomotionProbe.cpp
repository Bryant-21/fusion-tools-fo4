#include "pch.h"

#include "LocomotionProbe.h"

#include "AttackSelectProbe.h"
#include "DevToolsService.h"
#include "DevToolsSettings.h"
#include "GameIDs.h"

#include <RE/S/SubgraphIdentifier.h>

#include <cstring>

namespace fusiontools {
    namespace {
        // Names come from the shipped behavior graphs, so an unresolved lookup means the actor has no such variable. It prints `-`.

        // FO4 binds a MOVT by name: the graph declares iState_<Name> and the engine picks the MOVT whose MNAM == <Name>,
        // exact case. Only iState changes at runtime; the iState_* entries are constants mapping a value to a MOVT name.
        const auto& StateVars()
        {
            static const RE::BSFixedString values[] = {
            "iState",
            "iState_MoleMinerDefault",
            "iState_MoleMinerMelee",
            "iState_MoleMinerGun",
            "iState_MoleMinerSighted",
            "iState_MoleMinerBlocking",
            "iState_MoleMinerScreenspace",
            "iState_ScorchedDefault",
            "iState_ScorchedMelee",
            "iState_ScorchedGun",
            "iState_NPCDefault",
            "iState_NPCMelee",
            };
            return values;
        }

        // None of these selects the gait: MTLocomotionBlend_SM's transitions on the Walk/Jog/Run events do.
        // iSyncLocomotionSpeed is bound to startStateId, but Fallout4.exe never names it, so it stays at its authored 0.
        // Only iSyncIdleLocomotion is engine-written (Actor::InitializeAnimationGraphVariables, speed >= threshold).
        // iLocomotionSpeedState, iLocomotionType and iLocomotionSpeed come from the converted graphs; the engine never reads them.
        const auto& GaitVars()
        {
            static const RE::BSFixedString values[] = {
            "iSyncLocomotionSpeed",
            "iSyncWalkRun",
            "iSyncSneakWalkRun",
            "iSyncSprintState",
            "iSyncIdleLocomotion",
            "iLocomotionSpeedState",
            "iLocomotionType",
            "iLocomotionSpeed",
            "iLocomotionState",
            "iWalkState",
            };
            return values;
        }

        // Speed is what the engine requests, in units/sec. Under bGraphDriven the engine moves at SampledSpeed, the playing
        // clip's speed, instead of the Movement Type's.
        const auto& SpeedVars()
        {
            static const RE::BSFixedString values[] = {
            "Speed",
            "B21_LocomotionSpeed",
            "SpeedSmoothed",
            "speedDamped",
            "SampledSpeed",
            "fSpeedWalk",
            "fSpeedRun",
            "fSpeedParameter",
            "Direction",
            };
            return values;
        }

        // With root motion a clip plays at requested/natural speed. MTBehavior binds the *SpeedMult trio to playbackSpeed on
        // the Walk/Jog/RunForward clip generators; the root-level fLocomotion*PlaybackSpeed names are not what clips read.
        const auto& ScaleVars()
        {
            static const RE::BSFixedString values[] = {
            "WalkSpeedMult",
            "JogSpeedMult",
            "RunSpeedMult",
            "WalkForwardSpeedMult",
            "WalkBackwardSpeedMult",
            "JogForwardSpeedMult",
            "RunForwardSpeedMult",
            "fLocomotionWalkPlaybackSpeed",
            "fLocomotionJogPlaybackSpeed",
            "fLocomotionRunPlaybackSpeed",
            "playbackSpeed",
            "fWalkForwardSpeedMult",
            "fWalkBackwardSpeedMult",
            "fJogSpeedMult",
            "fRunSpeedMult",
            };
            return values;
        }

        // Who owns translation. If the actor is animation-driven, MOVT speeds are requests that
        // only matter through the playback scale above; if graph-driven, they move it directly.
        const auto& DriveVars()
        {
            static const RE::BSFixedString values[] = {
            "bGraphDriven",
            "bAnimationDriven",
            "bGraphDrivenRotation",
            "bIsSynced",
            // MTBehavior's own bools; bFreezeSpeedUpdate pins Speed wherever it was.
            "IsSprinting",
            "bFreezeSpeedUpdate",
            };
            return values;
        }

        const auto& CombatFlags()
        {
            static const RE::BSFixedString values[] = {
                "IsAttackReady",
                "bEnableAttackReady",
                "bDisableAttackReady",
                "bDisableIsAttackReady",
                "isReloading",
                "bIsReloading",
                "bIsBoltCharge",
            };
            return values;
        }

        const auto& CombatStates()
        {
            static const RE::BSFixedString values[] = {
                "iAttackState",
                "iCombatState",
                "iSyncTurnState",
            };
            return values;
        }

        const auto& TurnVars()
        {
            static const RE::BSFixedString values[] = {
                "TurnDelta",
                "TurnDeltaSmoothed",
            };
            return values;
        }

        // Kept out of AttackSelectProbe's list, where a vanilla race would arm per-entry logging and spend its budget.
        // The player runs a different graph, so a HumanRace NPC is the control. Full form id: the low 24 bits alone would
        // also match a SeventySix.esm record.
        constexpr std::uint32_t kVanillaControlRaceFormId = 0x00013746;  // HumanRace

        // ActorState::GetMoveModeForMaxSpeed masks moveMode with 0xF3F and ORs in one gait bit,
        // indexed by ActorPackage::preferredSpeed (0=Walk 1=Jog 2=Run 3=FastWalk):
        //     index 0 -> 0x40    index 1 -> 0x1000    index 2 -> 0x80    index 3 -> 0x2000
        const char* GaitOfMoveMode(std::uint32_t a_moveMode)
        {
            switch (a_moveMode & 0x30C0u) {
                case 0x0040: return "Walk";
                case 0x1000: return "Jog";
                case 0x0080: return "Run";
                case 0x2000: return "FastWalk";
                case 0x0000: return "<none>";
                default: return "<multiple>";
            }
        }

        // AIProcess::CalculateMoveMode applies the package's preferredSpeed only when this bit of
        // modifiedPackageFlag is set; otherwise the actor keeps its current mode.
        constexpr std::uint32_t kPackageOverridesSpeed = 1u << 13;

        const char* const kPreferredSpeeds[] = { "Walk", "Jog", "Run", "FastWalk" };

        std::string DescribePackage(RE::Actor* a_actor)
        {
            auto* process = a_actor->currentProcess;
            if (!process) {
                return "package <no AIProcess>";
            }
            auto& running = process->currentPackage;
            const auto speed = static_cast<std::int32_t>(running.preferredSpeed);
            const char* speedName =
                (speed >= 0 && speed < 4) ? kPreferredSpeeds[speed] : "<out of range>";
            auto* package = running.package;
            auto editorID = package ? DevToolsService::LookupEditorID(package) : std::string{};
            auto out = std::format(
                "package [{:08X}] '{}'  preferredSpeed={} ({})  overridesSpeed={}  "
                "flags=0x{:08X}  proc={}",
                package ? package->GetFormID() : 0,
                editorID.empty() ? "<no editor id>" : editorID.c_str(), speed, speedName,
                (running.modifiedPackageFlag & kPackageOverridesSpeed) ? 1 : 0,
                running.modifiedPackageFlag, running.currentProcedureIndex);

            // Both move-mode write paths gate on bit 13 at +0x24 of GetActorPackageThatIsRunning(), not of currentPackage, and
            // fall back to 0x41 (Walk) when it is clear. Read the object the engine branches on.
            static REL::Relocation<std::byte*(RE::AIProcess*)> runningPackage{
                REL::ID({ 314318, 2232350 }) };
            if (auto* engine = runningPackage(process)) {
                std::uint32_t engineFlags{};
                std::memcpy(&engineFlags, engine + 0x24, sizeof(engineFlags));
                const auto enginePreferred = static_cast<std::uint32_t>(engine[0x2B]);
                out += std::format(
                    "  enginePkg=+0x24=0x{:08X} bit13={} +0x2B={} sameAsField={}", engineFlags,
                    (engineFlags >> 13) & 1, enginePreferred,
                    engine == reinterpret_cast<std::byte*>(&running) ? 1 : 0);
            } else {
                out += "  enginePkg=<null: move mode forced to 0x41 Walk>";
            }
            return out;
        }

        // HighProcessData::currentMovementType (+0x1A0 in CommonLibF4's single layout) is trusted only once its interned
        // typeName Entry* equals some BGSMovementType's own. The pointer is read by memcpy and never dereferenced before it
        // matches: c_str() and operator== on a garbage BSFixedString would both dereference it.
        const void* InternedEntry(const RE::BSFixedString& a_string)
        {
            const void* entry = nullptr;
            std::memcpy(&entry, std::addressof(a_string), sizeof(entry));
            return entry;
        }

        RE::BGSMovementType* FindMovementType(const void* a_entry)
        {
            static const auto index = [] {
                std::unordered_map<const void*, RE::BGSMovementType*> built;
                if (auto* handler = RE::TESDataHandler::GetSingleton()) {
                    for (auto* movt : handler->GetFormArray<RE::BGSMovementType>()) {
                        if (movt) {
                            built.emplace(InternedEntry(movt->movementTypeData.typeName), movt);
                        }
                    }
                }
                return built;
            }();

            if (!a_entry) {
                return nullptr;
            }
            const auto found = index.find(a_entry);
            return found != index.end() ? found->second : nullptr;
        }

        // Null when the layout cannot be corroborated; every HighProcessData read in this file goes through here.
        RE::HighProcessData* TrustedHigh(RE::Actor* a_actor)
        {
            auto* process = a_actor->currentProcess;
            auto* high = process ? process->high : nullptr;
            if (!high) {
                return nullptr;
            }
            return FindMovementType(InternedEntry(high->currentMovementType.typeName)) ? high
                                                                                      : nullptr;
        }

        float ReadActorValue(RE::Actor* a_actor, std::uint32_t a_formId);

        // Inputs to Actor::CanRun's two non-player false branches (GetMobilityCrippled from the leg conditions,
        // IsOverEncumbered from CarryWeight); neither function has a clean next-gen Address Library id.
        constexpr std::uint32_t kLeftMobilityFormId = 0x000370;
        constexpr std::uint32_t kRightMobilityFormId = 0x000371;
        constexpr std::uint32_t kCarryWeightFormId = 0x0002DC;
        constexpr std::uint32_t kHealthFormId = 0x0002D4;

        std::string DescribeMovementType(RE::Actor* a_actor)
        {
            auto* process = a_actor->currentProcess;
            if (!process) {
                return "<no AIProcess>";
            }
            if (!process->high) {
                return std::format("<no high process; processLevel={}>",
                    static_cast<std::uint32_t>(process->processLevel));
            }
            auto* high = TrustedHigh(a_actor);
            if (!high) {
                return "<live movement type name is not an interned MOVT MNAM - "
                       "HighProcessData layout does not match this runtime, reading nothing>";
            }

            const auto& live = high->currentMovementType;
            auto* movt = FindMovementType(InternedEntry(live.typeName));
            auto editorID = DevToolsService::LookupEditorID(movt);

            // MaxSpeeds is float Speeds[7][4]: SPEED_DIRECTION by PACK_MAX_SPEED {WALK, JOG, RUN, FASTWALK}.
            // BGSMovementType::LoadMaxSpeeds loads xEdit's "Forward Walk" into JOG and "Forward Run" into RUN; WALK stays 0.0,
            // and FASTWALK is written only for FORWARD, as Run * 1.75.
            constexpr auto kForward =
                static_cast<std::size_t>(RE::Movement::SPEED_DIRECTION::kForward);
            const auto& forward = live.defaultData.speeds[kForward];
            const auto speed = static_cast<std::int32_t>(process->currentPackage.preferredSpeed);

            auto out = std::format(
                "MNAM='{}' [{:08X}] '{}'  fwd[walk/jog/run/fast]={:.1f}/{:.1f}/{:.1f}/{:.1f}  "
                "floatHeight={:.1f}",
                movt->movementTypeData.typeName.c_str(), movt->GetFormID(),
                editorID.empty() ? "<no editor id>" : editorID.c_str(), forward[0], forward[1],
                forward[2], forward[3], live.floatHeight);
            if (speed >= 0 && speed < 4) {
                out += std::format("  fwd[preferredSpeed={} {}]={:.1f}", speed,
                    kPreferredSpeeds[speed], forward[speed]);
            }

            // live is the actor's own copy, and the engine rewrites it. A uniform live/record ratio is just actor scale.
            const auto& record = movt->movementTypeData.defaultData.speeds[kForward];
            out += std::format("  record[0..3]={:.1f}/{:.1f}/{:.1f}/{:.1f}", record[0], record[1],
                record[2], record[3]);
            if (record[1] > 0.0F && record[2] > 0.0F) {
                out += std::format("  liveOverRecord jog={:.3f} run={:.3f}", forward[1] / record[1],
                    forward[2] / record[2]);
            }

            // ModifyMovementTypeBasedOnCurrentState can flatten RUN onto JOG three ways: the speed-contour clamp and the run floor
            // (four translation directions only) and !CanRun() (all seven). For a non-player, CanRun is false on a crippled leg,
            // over-encumbrance without a perk override, or swimming.
            static REL::Relocation<bool(RE::Actor*)> canRun{ REL::ID({ 671915, 2229630 }) };
            out += std::format("  CanRun={}", canRun(a_actor) ? "true" : "FALSE <- engine "
                "refused this actor a run; RUN slot was overwritten with JOG on all 7 dirs");

            // With CanRun true, the run floor Speeds[dir][RUN] = max(m * RUN, JOG), where m = 1 - (1 - r) * t,
            // r = GetHavokMovementMult(drawn weapon weight) and t is the 0x61 perk entry point, rewrites RUN only.
            // floorAt is the m below which the floor wins for this record.
            static REL::Relocation<float(RE::Actor*)> drawnWeaponWeight{
                REL::ID({ 976736, 2227193 }) };
            static REL::Relocation<float(float)> havokMovementMult{
                REL::ID({ 1046117, 2209053 }) };
            const auto weight = drawnWeaponWeight(a_actor);
            out += std::format("  drawnWeaponWeight={:.2f} havokMoveMult={:.3f}", weight,
                havokMovementMult(weight));
            if (record[2] > 0.0F) {
                out += std::format(" floorAt={:.3f}", record[1] / record[2]);
            }

            // live is a cache written some earlier frame, so replay ComputeCurrentMovementType's two calls on a scratch copy:
            //   record    -> what the MOVT form ships
            //   afterRace -> TESRace::GetMovementTypeDataForMovementType, the RACE's per-movement-type overrides
            //   afterMod  -> Actor::ModifyMovementTypeBasedOnCurrentState: clamps, floor, scales and the !CanRun() RUN = JOG copy
            // Pass the record being printed, not the actor's current movement type, or the two get spliced together.
            static REL::Relocation<void(RE::TESRace*, const RE::BGSMovementType*,
                RE::Movement::TypeData&)>
                raceMovementData{ REL::ID({ 442785, 2208122 }) };
            static REL::Relocation<void(RE::Actor*, RE::Movement::TypeData&)> modifyCurrentState{
                REL::ID({ 1149924, 2230530 }) };
            static REL::Relocation<void(RE::Actor*, RE::Movement::TypeData&)> animStateModifier{
                REL::ID({ 986686, 2230293 }) };
            if (a_actor->race) {
                auto scratch = movt->movementTypeData;
                raceMovementData(a_actor->race, movt, scratch);
                const auto& afterRace = scratch.defaultData.speeds[kForward];
                out += std::format("  afterRace[0..3]={:.1f}/{:.1f}/{:.1f}/{:.1f}", afterRace[0],
                    afterRace[1], afterRace[2], afterRace[3]);

                // The modifier's first step alone: JOG = min(samples[0], JOG), RUN = min(samples[count-1], RUN) over the four
                // translation directions, from the contour's static sample array rather than the playing clip.
                auto animOnly = scratch;
                animStateModifier(a_actor, animOnly);
                const auto& afterAnim = animOnly.defaultData.speeds[kForward];
                out += std::format("  afterAnim[0..3]={:.1f}/{:.1f}/{:.1f}/{:.1f}", afterAnim[0],
                    afterAnim[1], afterAnim[2], afterAnim[3]);

                modifyCurrentState(a_actor, scratch);
                const auto& afterMod = scratch.defaultData.speeds[kForward];
                out += std::format("  afterMod[0..3]={:.1f}/{:.1f}/{:.1f}/{:.1f}", afterMod[0],
                    afterMod[1], afterMod[2], afterMod[3]);

                // YAW separates the !CanRun() flatten (all seven directions) from the clamp and floor (translation only).
                constexpr auto kYaw = static_cast<std::size_t>(RE::Movement::SPEED_DIRECTION::kYaw);
                const auto& yaw = scratch.defaultData.speeds[kYaw];
                out += std::format(" yaw[jog/run]={:.1f}/{:.1f}", yaw[1], yaw[2]);
            }

            // AnimationSpeedContour holds two BSTArray<BSTTuple<float, RequestedSpeed>> at +0x10 and +0x28: stride 8, key then
            // value, data pointer first. Which following u32 is size and which capacity is unknown, so both are printed.
            static REL::Relocation<bool(const RE::Actor&)> useSpeedContours{
                REL::ID({ 272153, 2236396 }) };
            static REL::Relocation<bool(const void*, void**)> getActiveContour{
                REL::ID({ 1388221, 2214292 }) };
            const auto moduleBase = useSpeedContours.address() - useSpeedContours.offset();
            out += std::format("  useContours={}", useSpeedContours(*a_actor) ? 1 : 0);
            void* contour = nullptr;
            const auto* holder = reinterpret_cast<const std::byte*>(a_actor) + 0x48;

            // GetActiveContourFromHolder derives a (SubgraphIdentifier, state-machine name) pair from the holder, finds the
            // AnimationSpeedInformation by identifier, then calls GetContourForStateMachine(name, out): the contour is keyed by
            // state-machine name. Only that last call is one function on both builds (487132 / 2257825). AE merged the first
            // step into one callee with an AE-only id; OG repeats it: holder vfunc 04 for the manager, then VisitActiveGraph
            // with the lambda's captures { bool* found, SubgraphIdentifier*, BSFixedString* }.
            if (ids::CallSitesMeasured()) {
                RE::SubgraphIdentifier subgraph{ 0 };
                RE::BSFixedString stateMachine{};
                bool keyed = false;
                if (REX::FModule::IsRuntimeOG()) {
                    static REL::Relocation<void(RE::BSAnimationGraphManager*, void**)> visitActiveGraph{
                        ids::BSAnimationGraphManager::VisitActiveGraphContourKeyOG };
                    RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
                    if (static_cast<const RE::IAnimationGraphManagerHolder*>(a_actor)
                            ->GetAnimationGraphManagerImpl(manager) && manager) {
                        void* captures[] = { &keyed, &subgraph, &stateMachine };
                        void* functor = captures;
                        visitActiveGraph(manager.get(), &functor);
                    }
                } else {
                    static REL::Relocation<bool (*)(const void*, RE::SubgraphIdentifier*, RE::BSFixedString*)> contourKey{
                        ids::BSAnimationGraphManager::ContourKeyAE };
                    keyed = contourKey(holder, &subgraph, &stateMachine);
                }
                if (keyed) {
                    out += std::format("  key=[subgraph={:#x} sm='{}']", subgraph.identifier,
                        stateMachine.empty() ? "" : stateMachine.c_str());
                } else {
                    out += "  key=<holder supplied no contour key>";
                }
            }

            if (getActiveContour(holder, &contour) && contour) {
                const auto* base = reinterpret_cast<const std::byte*>(contour);

                // The contour's class (SpeedSampled, Collection or IndividualClip), logged as a module-relative vtable
                // address. The image base comes from a resolved relocation (address() - offset()).
                const void* vtable{};
                std::memcpy(&vtable, base, sizeof(vtable));
                out += std::format(" vtbl={:#x}",
                    reinterpret_cast<std::uintptr_t>(vtable) - moduleBase);

                for (const std::size_t arrayOffset : { std::size_t{ 0x10 }, std::size_t{ 0x28 } }) {
                    const std::byte* data{};
                    std::uint32_t first{};
                    std::uint32_t second{};
                    std::memcpy(&data, base + arrayOffset, sizeof(data));
                    std::memcpy(&first, base + arrayOffset + 0x08, sizeof(first));
                    std::memcpy(&second, base + arrayOffset + 0x0C, sizeof(second));
                    const auto plausible = [](std::uint32_t value) { return value > 0 && value <= 4096; };
                    const std::uint32_t count = plausible(second) ? second
                        : plausible(first)                        ? first
                                                                  : 0u;
                    out += std::format("  arr@{:#x}[u32={}/{} n={}]", arrayOffset, first, second,
                        count);
                    if (!data || count == 0) {
                        continue;
                    }
                    // Log every entry: a range alone can't show duplicated or degenerate pairs.
                    const auto capped = std::min<std::uint32_t>(count, 16);
                    for (std::uint32_t i = 0; i < capped; ++i) {
                        float key{};
                        float value{};
                        std::memcpy(&key, data + static_cast<std::size_t>(i) * 8, sizeof(key));
                        std::memcpy(&value, data + static_cast<std::size_t>(i) * 8 + 4, sizeof(value));
                        out += std::format(" {:.2f}:{:.1f}", key, value);
                    }
                }
                // Mirrors the caller's epilogue: lock dec [contour+8], and on zero the vtable[0] scalar-deleting destructor with 1.
                // Skipping it leaks a reference every tick; getting it wrong double-frees.
                auto* refCount = reinterpret_cast<volatile long*>(
                    const_cast<std::byte*>(base) + 8);
                if (_InterlockedDecrement(refCount) == 0) {
                    auto** vtable = *reinterpret_cast<void***>(contour);
                    reinterpret_cast<void (*)(void*, std::uint32_t)>(vtable[0])(contour, 1);
                }
            } else {
                out += "  contour=<none: this actor's graph supplies no speed contour>";
            }

            // A leg condition at or below zero is a crippled limb; a CarryWeight of zero makes any carried item over-encumbrance.
            out += std::format("  legs[L/R]={:.1f}/{:.1f} carryWeight={:.1f} health={:.1f}",
                ReadActorValue(a_actor, kLeftMobilityFormId),
                ReadActorValue(a_actor, kRightMobilityFormId),
                ReadActorValue(a_actor, kCarryWeightFormId),
                ReadActorValue(a_actor, kHealthFormId));
            return out;
        }

        // Read from data members, not Actor::IsInCombat (vtable 0x0FE): a mis-indexed virtual calls an unrelated function,
        // while a mis-offset handle only fails to resolve. A resolved currentCombatTarget corroborates the offsets.
        std::string DescribeCombat(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
        {
            std::string out = std::format("combatController={}  combatTarget=",
                a_actor->combatController ? "yes" : "no");
            if (auto target = a_actor->currentCombatTarget.get(); target) {
                out += std::format("[{:08X}]{}", target->GetFormID(),
                    target.get() == a_player ? " PLAYER" : "");
            } else {
                out += "<none>";
            }

            auto* process = a_actor->currentProcess;
            if (!process) {
                return out + "  <no AIProcess>";
            }
            out += "  procTarget=";
            if (auto target = process->target.get(); target) {
                out += std::format("[{:08X}]", target->GetFormID());
            } else {
                out += "<none>";
            }
            out += std::format("  processLevel={}  ignoringCombat={}",
                static_cast<std::uint32_t>(process->processLevel), process->ignoringCombat ? 1 : 0);

            if (auto* high = TrustedHigh(a_actor); high) {
                out += std::format("  pathDesired={:.1f}  pathCurrent={:.1f}  distToPlayer={:.0f}",
                    high->pathingDesiredMovementSpeed.Length(),
                    high->pathingCurrentMovementSpeed.Length(),
                    std::sqrt(high->distanceSqFromPlayer));
            }
            return out;
        }

        constexpr std::uint32_t kSampleIntervalMs = 1000;
        constexpr std::size_t kSlots = 8;

        // Per-actor throttle. Packed as formID<<32 | lastTickMs/1000 so a slot can be claimed by
        // a different actor with one atomic store; a stolen slot costs at most one extra line.
        std::atomic_uint64_t g_slots[kSlots]{};

        bool ClaimSlot(std::atomic_uint64_t* a_slots, std::size_t a_count, std::uint32_t a_formId,
            std::uint32_t a_intervalMs)
        {
            const auto now = static_cast<std::uint32_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
            auto& slot = a_slots[a_formId % a_count];
            const auto packed = slot.load(std::memory_order_relaxed);
            const auto owner = static_cast<std::uint32_t>(packed >> 32);
            const auto lastMs = static_cast<std::uint32_t>(packed & 0xFFFFFFFFull);
            if (owner == a_formId && now - lastMs < a_intervalMs) {
                return false;
            }
            slot.store((static_cast<std::uint64_t>(a_formId) << 32) | now,
                std::memory_order_relaxed);
            return true;
        }

        bool ShouldSample(std::uint32_t a_formId)
        {
            return ClaimSlot(g_slots, kSlots, a_formId, kSampleIntervalMs);
        }

        std::string ReadFloats(const RE::IAnimationGraphManagerHolder* a_holder,
            const RE::BSFixedString* a_names, std::size_t a_count)
        {
            std::string out;
            for (std::size_t i = 0; i < a_count; ++i) {
                float value = 0.0f;
                if (a_holder->GetGraphVariableImplFloat(a_names[i], value)) {
                    out += std::format("{}={:.2f}  ", a_names[i].c_str(), value);
                } else {
                    out += std::format("{}=-  ", a_names[i].c_str());
                }
            }
            return out;
        }

        std::string ReadInts(const RE::IAnimationGraphManagerHolder* a_holder,
            const RE::BSFixedString* a_names, std::size_t a_count)
        {
            std::string out;
            for (std::size_t i = 0; i < a_count; ++i) {
                std::int32_t value = 0;
                if (a_holder->GetGraphVariableImplInt(a_names[i], value)) {
                    out += std::format("{}={}  ", a_names[i].c_str(), value);
                } else {
                    out += std::format("{}=-  ", a_names[i].c_str());
                }
            }
            return out;
        }

        std::string ReadBools(const RE::IAnimationGraphManagerHolder* a_holder,
            const RE::BSFixedString* a_names, std::size_t a_count)
        {
            std::string out;
            for (std::size_t i = 0; i < a_count; ++i) {
                bool value = false;
                if (a_holder->GetGraphVariableImplBool(a_names[i], value)) {
                    out += std::format("{}={}  ", a_names[i].c_str(), value ? 1 : 0);
                } else {
                    out += std::format("{}=-  ", a_names[i].c_str());
                }
            }
            return out;
        }

        // By form id: FO4 keeps no EditorIDs at runtime.
        constexpr std::uint32_t kSpeedMultFormId = 0x0002DA;

        float ReadActorValue(RE::Actor* a_actor, std::uint32_t a_formId)
        {
            auto* avInfo = RE::TESForm::GetFormByID<RE::ActorValueInfo>(a_formId);
            if (!avInfo) {
                return -1.0f;
            }
            return a_actor->GetActorValue(*avInfo);
        }

        float ReadSpeedMult(RE::Actor* a_actor)
        {
            return ReadActorValue(a_actor, kSpeedMultFormId);
        }

        // Walks the active graph with the engine's own traversal. BSAnimGraphVisit::BShkbVisitor has three slots
        // (scalar-deleting dtor, TraverseAnimationGraphNodes, Visit); the traversal reads this+0x08 (hkbCharacter) and
        // this+0x10 (child-flag mask), recurses through slot 1 and hands each node to slot 2. A struct of that shape with a
        // hand-built vtable is therefore a valid visitor, and slot 1 is borrowed from the engine's BShkbVisitor vtable
        // (Address Library 1245292). Slot 2 is pure virtual in the base; FO4's own ClipTimeVisitor overrides it the same way.

        // From the engine's Havok reflection tables (hkbClipGenerator::Members and friends); FO4's ClipTimeVisitor::Visit
        // reads node+0x43 and node+0x90 the same way on both builds (AE 0x817CE2).
        constexpr std::ptrdiff_t kGraphCharacter = 0x1C8;     // BShkbAnimationGraph::CharacterInstance
        constexpr std::ptrdiff_t kGraphRootBehavior = 0x378;  // BShkbAnimationGraph::sphkbBehaviorGraph
        constexpr std::ptrdiff_t kNodeName = 0x038;           // hkbNode::name
        constexpr std::ptrdiff_t kNodeType = 0x043;           // hkbNode::type
        constexpr std::ptrdiff_t kBehaviorRefName = 0x088;    // hkbBehaviorReferenceGenerator::behaviorName
        constexpr std::ptrdiff_t kClipAnimationName = 0x090;  // hkbClipGenerator::animationName
        constexpr std::ptrdiff_t kClipPlaybackSpeed = 0x0B0;  // hkbClipGenerator::playbackSpeed

        // `hkbNodeType`, from its Havok reflection enum. Compare node types, not RTTI or vtables: that's the test the engine uses.
        constexpr std::uint8_t kNodeTypeBehaviorReference = 2;
        constexpr std::uint8_t kNodeTypeClipGenerator = 4;

        // FLAG_ACTIVE_ONLY, as FO4's GetAnimTimeFunctor passes. Leaving out 8 (FLAG_IGNORE_REFERENCED_BEHAVIORS) lets the
        // walk descend into MTBehavior and the other referenced behavior files.
        constexpr std::int32_t kActiveChildrenOnly = 1;

        // An `hkStringPtr`'s low bit is Havok's "owns the buffer" flag. Always mask it; the engine does the same
        // `and rbx, -2` at every use site.
        const char* HkString(const void* a_object, std::ptrdiff_t a_offset)
        {
            const auto raw = *reinterpret_cast<const std::uintptr_t*>(
                static_cast<const std::byte*>(a_object) + a_offset);
            return reinterpret_cast<const char*>(raw & ~std::uintptr_t{ 1 });
        }

        const char* Text(const char* a_text) { return (a_text && *a_text) ? a_text : "-"; }

        constexpr std::size_t kMaxClips = 12;
        constexpr std::size_t kMaxLocomotionNodes = 12;
        constexpr std::int32_t kMaxDepth = 64;

        struct ClipVisitor {
            // The BShkbVisitor prefix. Don't reorder: the engine's traversal indexes these fields directly.
            const void* vtable;
            void* character;
            std::int32_t childFlags;

            std::int32_t depth;
            const char* behaviorAtDepth[kMaxDepth];

            struct Entry {
                const char* node;
                const char* animation;
                const char* behavior;
                float playbackSpeed;
            };
            Entry clips[kMaxClips];
            std::size_t count;
            const char* locomotionNodes[kMaxLocomotionNodes];
            std::size_t locomotionCount;
        };

        static_assert(offsetof(ClipVisitor, character) == 0x08);
        static_assert(offsetof(ClipVisitor, childFlags) == 0x10);

        using TraverseFn = std::uint32_t (*)(void*, void*);

        TraverseFn EngineTraverse()
        {
            static const TraverseFn traverse = [] {
                REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE::BSAnimGraphVisit__BShkbVisitor[0] };
                return *reinterpret_cast<TraverseFn*>(vtbl.address() + sizeof(void*));
            }();
            return traverse;
        }

        // The engine recurses through slot 1, so wrapping it sees every descent; clearing the new depth on the way in keeps
        // a sibling subtree's behavior name from leaking into the next.
        std::uint32_t Descend(void* a_self, void* a_node)
        {
            auto& visitor = *static_cast<ClipVisitor*>(a_self);
            if (visitor.depth + 1 >= kMaxDepth) {
                return 0;
            }
            ++visitor.depth;
            visitor.behaviorAtDepth[visitor.depth] = nullptr;
            const auto control = EngineTraverse()(a_self, a_node);
            --visitor.depth;
            return control;
        }

        // Allocation-free and non-throwing: it runs inside an engine stack frame, so an exception would unwind through Havok.
        std::uint32_t VisitNode(void* a_self, void* a_node)
        {
            auto& visitor = *static_cast<ClipVisitor*>(a_self);
            const auto* name = HkString(a_node, kNodeName);
            if (name && visitor.locomotionCount < kMaxLocomotionNodes &&
                (std::strstr(name, "Locomotion") || std::strstr(name, "B21_FO76_"))) {
                visitor.locomotionNodes[visitor.locomotionCount++] = name;
            }
            const auto type = *(static_cast<const std::uint8_t*>(a_node) + kNodeType);
            if (type == kNodeTypeBehaviorReference) {
                visitor.behaviorAtDepth[visitor.depth] = HkString(a_node, kBehaviorRefName);
            } else if (type == kNodeTypeClipGenerator && visitor.count < kMaxClips) {
                const char* behavior = nullptr;
                for (auto d = visitor.depth; d >= 0 && !behavior; --d) {
                    behavior = visitor.behaviorAtDepth[d];
                }
                visitor.clips[visitor.count++] = {
                    HkString(a_node, kNodeName),
                    HkString(a_node, kClipAnimationName),
                    behavior,
                    *reinterpret_cast<const float*>(
                        static_cast<const std::byte*>(a_node) + kClipPlaybackSpeed),
                };
            }
            return 0;  // the traversal stops on 1; 0 keeps walking
        }

        // The visitor lives on the stack: never free it.
        void* NotDeleted(void* a_self, std::uint32_t) { return a_self; }

        using AnyFn = void (*)();
        const AnyFn kVisitorVTable[3] = {
            reinterpret_cast<AnyFn>(&NotDeleted),
            reinterpret_cast<AnyFn>(&Descend),
            reinterpret_cast<AnyFn>(&VisitNode),
        };

        // a_use runs under the graph lock: the visitor's names point into nodes the update may retire once it is released.
        template <class Use>
        bool CollectActiveClips(RE::TESObjectREFR* a_refr, ClipVisitor& a_visitor, Use&& a_use)
        {
            RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
            const auto* holder = static_cast<const RE::IAnimationGraphManagerHolder*>(a_refr);
            if (!holder->GetAnimationGraphManagerImpl(manager) || !manager) {
                return false;
            }

            // The lock FO4's own BSAnimationGraphManager::VisitActiveGraph takes (+0xC8): the animation update runs on a worker
            // job and can retire nodes under a reader. It is reentrant.
            const RE::BSAutoLock lock{ manager->updateLock };
            if (manager->activeGraph >= manager->graph.size()) {
                return false;
            }
            auto* graph = manager->graph[manager->activeGraph].get();
            if (!graph) {
                return false;
            }

            const auto base = reinterpret_cast<std::uintptr_t>(graph);
            auto* root = *reinterpret_cast<void**>(base + kGraphRootBehavior);
            if (!root) {
                return false;
            }

            a_visitor.vtable = kVisitorVTable;
            a_visitor.character = reinterpret_cast<void*>(base + kGraphCharacter);
            a_visitor.childFlags = kActiveChildrenOnly;
            a_visitor.depth = -1;
            a_visitor.count = 0;
            a_visitor.locomotionCount = 0;
            Descend(std::addressof(a_visitor), root);
            a_use();
            return true;
        }

        constexpr std::uint32_t kClipIntervalMs = 100;
        constexpr std::size_t kClipSlots = 32;
        std::atomic_uint64_t g_clipSlots[kClipSlots]{};
        std::atomic_uint64_t g_clipSignatures[kClipSlots]{};

        // Mixing in the actor id makes a slot stolen by another actor mismatch, which costs an extra line instead of a swallowed one.
        std::uint64_t Signature(std::uint32_t a_formId, const ClipVisitor& a_visitor)
        {
            std::uint64_t hash = 0xCBF29CE484222325ull ^ a_formId;
            const auto mix = [&hash](const char* a_text) {
                for (const char* c = Text(a_text); *c; ++c) {
                    hash = (hash ^ static_cast<std::uint8_t>(*c)) * 0x100000001B3ull;
                }
                hash = (hash ^ 0xFFu) * 0x100000001B3ull;
            };
            for (std::size_t i = 0; i < a_visitor.count; ++i) {
                mix(a_visitor.clips[i].node);
                mix(a_visitor.clips[i].animation);
            }
            for (std::size_t i = 0; i < a_visitor.locomotionCount; ++i) {
                mix(a_visitor.locomotionNodes[i]);
            }
            return hash | 1;  // 0 is reserved for "this slot has never been sampled"
        }

        void SampleActiveClips(RE::TESObjectREFR* a_refr, RE::Actor* a_actor)
        {
            const auto formId = a_refr->GetFormID();
            if (!ClaimSlot(g_clipSlots, kClipSlots, formId, kClipIntervalMs)) {
                return;
            }

            ClipVisitor visitor{};
            std::vector<std::string> lines;
            CollectActiveClips(a_refr, visitor, [&] {
                const auto signature = Signature(formId, visitor);
                auto& cached = g_clipSignatures[formId % kClipSlots];
                if (cached.exchange(signature, std::memory_order_relaxed) == signature) {
                    return;
                }
                auto* race = a_actor->race;
                lines.push_back(std::format("Clip [{:08X}] race=[{:08X}] active={}", formId,
                    race ? race->GetFormID() : 0, visitor.count));
                for (std::size_t i = 0; i < visitor.count; ++i) {
                    const auto& clip = visitor.clips[i];
                    lines.push_back(std::format("                 '{}'  anim='{}'  playback={:.2f}  behavior='{}'",
                        Text(clip.node), Text(clip.animation), clip.playbackSpeed,
                        Text(clip.behavior)));
                }
                for (std::size_t i = 0; i < visitor.locomotionCount; ++i) {
                    lines.push_back(std::format("GaitNode [{:08X}] '{}'", formId,
                        Text(visitor.locomotionNodes[i])));
                }
            });
            for (const auto& line : lines) {
                REX::INFO("{}", line);
            }
        }

        void EmitLine(RE::TESObjectREFR* a_refr, RE::Actor* a_actor, bool a_isPlayer,
            RE::PlayerCharacter* a_player)
        {
            auto* race = a_actor->race;
            const auto raceId = race ? race->GetFormID() : 0;

            // The character controller's planar velocity: vertical velocity is gravity, not gait.
            RE::NiPoint3 velocity{};
            a_refr->GetLinearVelocity(velocity);
            const float actual = std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y);

            float distance = -1.0f;
            if (a_player && !a_isPlayer) {
                const auto here = a_refr->GetPosition();
                const auto there = a_player->GetPosition();
                const auto dx = here.x - there.x;
                const auto dy = here.y - there.y;
                distance = std::sqrt(dx * dx + dy * dy);
            }

            const auto* holder = static_cast<const RE::IAnimationGraphManagerHolder*>(a_refr);

            REX::INFO("Locomotion [{:08X}] race=[{:08X}]{} actual={:.1f} u/s  SpeedMult={:.1f}  dist={:.0f}",
                a_refr->GetFormID(), raceId, a_isPlayer ? " PLAYER-CONTROL" : "", actual,
                ReadSpeedMult(a_actor), distance);
            if (((raceId & 0x00FFFFFFu) == 0x6C5D42 ||
                 (raceId & 0x00FFFFFFu) == 0x6FB703) && a_player) {
                const auto here = a_refr->GetPosition();
                const auto there = a_player->GetPosition();
                REX::INFO("Direction [{:08X}] headingRad={:.4f} velocityXY=({:.2f},{:.2f}) position=({:.2f},{:.2f},{:.2f}) playerDeltaXY=({:.2f},{:.2f})",
                    a_refr->GetFormID(), a_refr->data.angle.z, velocity.x, velocity.y,
                    here.x, here.y, here.z, there.x - here.x, there.y - here.y);
            }
            REX::INFO("                 speed  {}", ReadFloats(holder, SpeedVars(), std::size(SpeedVars())));
            REX::INFO("                 gait   {}", ReadInts(holder, GaitVars(), std::size(GaitVars())));
            REX::INFO("                 stance {}", ReadInts(holder, StateVars(), std::size(StateVars())));
            REX::INFO("                 scale  {}", ReadFloats(holder, ScaleVars(), std::size(ScaleVars())));
            REX::INFO("                 drive  {}", ReadBools(holder, DriveVars(), std::size(DriveVars())));
            REX::INFO("CombatGraph [{:08X}] flags {}", a_refr->GetFormID(),
                ReadBools(holder, CombatFlags(), std::size(CombatFlags())));
            REX::INFO("CombatGraph [{:08X}] state {}", a_refr->GetFormID(),
                ReadInts(holder, CombatStates(), std::size(CombatStates())));
            REX::INFO("CombatGraph [{:08X}] turn  {}", a_refr->GetFormID(),
                ReadFloats(holder, TurnVars(), std::size(TurnVars())));

            REX::INFO("Gait [{:08X}] moveMode=0x{:04X} ({})  forceRun={}  forceSneak={}  stance={}",
                a_refr->GetFormID(),
                static_cast<std::uint32_t>(a_actor->moveMode),
                GaitOfMoveMode(static_cast<std::uint32_t>(a_actor->moveMode)),
                static_cast<std::uint32_t>(a_actor->forceRun),
                static_cast<std::uint32_t>(a_actor->forceSneak),
                static_cast<std::uint32_t>(a_actor->stance));
            REX::INFO("Gait [{:08X}] {}", a_refr->GetFormID(), DescribePackage(a_actor));
            REX::INFO("MoveType [{:08X}] {}", a_refr->GetFormID(), DescribeMovementType(a_actor));
            REX::INFO("Combat [{:08X}] {}", a_refr->GetFormID(), DescribeCombat(a_actor, a_player));
            REX::INFO("                        weaponState={}  lifeState={}  flyState={}  meleeAttackState={}",
                static_cast<std::uint32_t>(a_actor->weaponState),
                static_cast<std::uint32_t>(a_actor->lifeState),
                static_cast<std::uint32_t>(a_actor->flyState),
                static_cast<std::uint32_t>(a_actor->meleeAttackState));
        }

        void SampleMotion(RE::Actor* a_actor)
        {
            static std::atomic_uint64_t slots[kClipSlots]{};
            if (!ClaimSlot(slots, kClipSlots, a_actor->GetFormID(), kClipIntervalMs)) {
                return;
            }
            RE::NiPoint3 velocity{};
            a_actor->GetLinearVelocity(velocity);
            const auto position = a_actor->GetPosition();
            REX::INFO("Motion [{:08X}] position=({:.2f},{:.2f},{:.2f}) velocity=({:.2f},{:.2f},{:.2f})",
                a_actor->GetFormID(), position.x, position.y, position.z,
                velocity.x, velocity.y, velocity.z);
        }
    }

    bool LocomotionProbe::IsSampledRace(std::uint32_t a_raceFormID)
    {
        return AttackSelectProbe::IsWatchedRace(a_raceFormID) ||
               a_raceFormID == kVanillaControlRaceFormId;
    }

    void LocomotionProbe::Sample(RE::TESObjectREFR* a_refr)
    {
        if (!DevToolsSettings::Get().LogLocomotion() || !a_refr) {
            return;
        }
        auto* actor = a_refr->As<RE::Actor>();
        if (!actor) {
            return;
        }

        auto* race = actor->race;
        if (!IsSampledRace(race ? race->GetFormID() : 0)) {
            return;
        }

        // Before the one-second throttle: a gait transition is over in a few frames. It has its own, shorter floor.
        SampleActiveClips(a_refr, actor);
        SampleMotion(actor);

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (player && player != actor) {
            SampleActiveClips(player, player);
            SampleMotion(player);
        }

        if (!ShouldSample(a_refr->GetFormID())) {
            return;
        }

        EmitLine(a_refr, actor, false, player);

        // The player is logged alongside as a calibration control, read directly: PlayerCharacter overrides
        // NotifyAnimationGraphImpl in its own vtable, so it never reaches this hook.
        if (player && player != actor && ShouldSample(player->GetFormID())) {
            EmitLine(player, player, true, player);
        }
    }
}
