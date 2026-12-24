#include "pch.h"

#include "AttackSelectProbe.h"

#include "DevToolsSettings.h"

#include "AnimEventProbe.h"
#include "GameIDs.h"

namespace fusiontools {
    namespace {
        // Combat picks a melee attack in CombatBehaviorContextMelee: GatherAttackData filters the BGSAttackDataMap into
        // candidates, then StartAttack weights them, picks one, revalidates it and builds the CombatAnimation.
        // This CommonLib fork has no prologue-relocating write_branch, so these hook call sites and leave every target
        // vanilla. Each site is its function's { OG, AE } ids plus the offset into it; every E8 site and its target were
        // checked on 1.10.163, 1.11.221 and 1.11.240.
        constexpr ids::RuntimeRva kCallGetAttackDataMap{ REL::ID({ 386378, 2243571 }), 0x91, 0x117 };  // inside GatherAttackData
        constexpr ids::RuntimeRva kCallCalculateAnimData{ REL::ID({ 386378, 2243571 }), 0x1A1, 0x240 };  // tail of GatherAttackData
        constexpr ids::RuntimeRva kCallStartAttack{ REL::ID({ 1060595, 2243574 }), 0x159, 0x1DD };  // inside CombatBehaviorAttack::Enter

        // StartAttack's gates run in order: CheckLimbCrippled (0xF7B6DB), IsTargetWithinStrikeAngle (0xF7B714), CheckAttack
        // (0xF7B7BC), then the CombatAnimation ctor (0xF7B7D7). Only CheckAttack's signature is measured (four
        // pointer/integer args, nothing in xmm); a call-site hook that mis-declares a float argument silently drops it.
        constexpr ids::RuntimeRva kCallCheckAttack{ REL::ID({ 1179803, 2243562 }), 0x4CC, 0x58C };

        // CalculateAnimationData writes attackTime from AnimTextData, not the .hkx: (eventTime - cropStart) / speed for one
        // interned event name. It stays 0.0 when GetAttackArray fails, returns an empty array, or no entry's name matches
        // BGSAttackData::event. Both hooks take only integer/pointer args.
        constexpr ids::RuntimeRva kCallGetAttackArray{ REL::ID({ 891003, 2243572 }), 0xF2, 0x14D };
        constexpr ids::RuntimeRva kFuncGetAttackArray{ REL::ID({ 849116, 2231105 }) };
        constexpr ids::RuntimeRva kCallCollectCombatData{ REL::ID({ 849116, 2231105 }), 0x5B, 0x5B };
        constexpr ids::RuntimeRva kFuncCollectCombatData{ REL::ID({ 52100, 2193925 }) };

        // The interned BSFixedString naming the event whose time becomes attackTime.
        constexpr ids::RuntimeRva kAttackClipEventNameGlobal{ REL::ID({ 106855, 2689414, 4796703 }) };

        // A BSScrapArray, not a heap BSTArray: the base order differs, so a BSTArray read takes the allocator for the data
        // pointer and the capacity for the count.
        constexpr std::ptrdiff_t kScrapData = 0x08;
        constexpr std::ptrdiff_t kScrapCapacity = 0x10;
        constexpr std::ptrdiff_t kScrapSize = 0x18;

        // InteractionCombatData: stride 0x28, BSFixedString event name at +0x18.
        constexpr std::size_t kIcdStride = 0x28;
        constexpr std::ptrdiff_t kIcdEventName = 0x18;

        // The engine matches at 0xF7F7A0 by interned BSStringPool::Entry pointer (cmp [rcx+0x18], rax). Interning the same
        // text here gives the same Entry*, so nothing is dereferenced; c_str() would read entry+0x08 and fault on junk.
        const auto& WantedEvents()
        {
            static const RE::BSFixedString values[] = {
                "meleeStart_TuskSwipe_Front", "meleeStart_TuskSwipe_Left", "meleeStart_TuskSwipe_Right",
                "meleeStart_TuskFierce_Front", "meleeStartCharge_1",
                "meleeStart_1", "meleeStart_2", "meleeStart_3", "meleeStart_4", "meleeStart_5",
                "meleeStart_6", "meleeStart_7", "MeleeStart_Left", "MeleeStart_Right",
                "MeleeStart_Backward1", "MeleeStart_Backward2",
                "MeleeStart_PeckLeft90", "MeleeStart_Lunge", "MeleeStart_PeckForward",
                "MeleeStart_KickForward", "meleeStart_StompBack180", "meleeStart_StompForward",
                "MeleeStart_PeckBack180", "meleeStart_StompLeft90", "meleeStart_KickLeft90",
                "meleeStart_KickRight90", "MeleeStart_PeckRight90", "meleeStart_StompRight90",
                "meleeStart_PeckForward", "meleeStart_PeckLeft90", "meleeStart_PeckRight90",
                "meleeStart_PeckBack180", "meleeStart_KickForward", "meleeStart_Lunge",
                // Sheepsquatch's events match no meleeStart* stem.
                "meleeAttackStartAOEQuills", "meleeAttackStartAOEStomp", "meleeAttackStartBackKick",
                "meleeAttackStartForwardLunge2", "meleeAttackStartForward_A",
            };
            return values;
        }

        // In the loop at 0x341547-0x34157B, rcx is the root's remapped name (roots._data + idx*0x20 + 8), the key the
        // AnimEventInfo map is probed with; rdx is a stack functor holding the root's SubgraphIdentifier at +0x08.
        // Both call sites need the hook: the functor's filters are shared, and an unhooked 0x341356 logs entries with no root.
        constexpr ids::RuntimeRva kCallForEachEventData{ REL::ID({ 52100, 2193925 }), 0x176, 0x166 };  // inside CollectCombatData
        constexpr ids::RuntimeRva kCallForEachEventData2{ REL::ID({ 1395779, 2193924 }), 0x156, 0x156 };
        constexpr ids::RuntimeRva kFuncForEachEventData{ REL::ID({ 744630, 2188799 }) };
        constexpr std::ptrdiff_t kFunctorSubgraphID = 0x08;
        constexpr std::uint32_t kMaxRootLines = 400;

        // Only these races enable per-entry logging: vanilla roots enumerate in bulk at startup and would spend the whole
        // line budget. SeventySix.esm ids, matched on the low 24 bits so a load-order change cannot disarm them.
        constexpr std::uint32_t kWatchedRaceObjectIds[] = {
            0x019D95, // ScorchBeastRace
            0x10CA5F, // ScorchedRace
            0x012E6B, // MoleMinerRace
            0x822A4D, // RadHogRace
            0x748739, // RadTurkeyRace
            0x00D191, // SnallyGasterRace
            0x479D50, // SheepsquatchRace
            0x6C5D42, // JerseyDevilRace
            0x6FB703, // LesserDevilRace
            0x01554D, // WendigoRace
            0x547992, // WendigoColossusRace
        };

        // g_raceOfInterest gates logging for a whole CollectCombatData call; g_rootOfInterest only labels the root.
        std::atomic_bool g_raceOfInterest{ false };
        std::atomic_bool g_rootOfInterest{ false };
        std::atomic_uint32_t g_entryIndex{ 0 };
        std::atomic_uint32_t g_filterLines{ 0 };

        bool IsWatchedRaceObjectId(std::uint32_t a_formId)
        {
            const auto objectId = a_formId & 0x00FFFFFFu;
            for (const auto watched : kWatchedRaceObjectIds) {
                if (objectId == watched) {
                    return true;
                }
            }
            return false;
        }

        const auto& ModRoots()
        {
            static const RE::BSFixedString values[] = {
                "Actors\\RadHog\\Behaviors\\RadHogCoreBehavior.hkx",
                "Actors\\RadHog\\Behaviors\\RadHogRootBehavior.hkx",
                "actors\\radhog\\Behaviors\\RadHogRootBehavior.hkx",
                "Actors\\Snallygaster\\Behaviors\\SnallygasterCoreBehavior.hkx",
                "Actors\\Snallygaster\\Behaviors\\SnallygasterRootBehavior.hkx",
                "Actors\\Sheepsquatch\\Behaviors\\SheepsquatchEverything.hkx",
                "Actors\\Sheepsquatch\\Behaviors\\SheepsquatchRootBehavior.hkx",
                "actors\\sheepsquatch\\Behaviors\\SheepsquatchRootBehavior.hkx",
            };
            return values;
        }

        // Labelling only; never gates logging.
        const auto& VanillaRoots()
        {
            static const RE::BSFixedString values[] = {
            "Actors\\Shared\\Behaviors\\StingwingSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\MirelurkRightArmInjuredWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\BehemothSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\GorillaSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\BloatflySharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\MirelurkBothArmsInjuredWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\MirelurkLeftArmInjuredWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\MirelurkSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\MirklurkKingSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\RadScorpionCriticalHitWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\FeralGhoulSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\YaoguaiSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\RadroachSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\BrahminSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\RadstagSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\FeralGhoulRightArmInjuredWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\AlienSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\FEVHoundSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\MirelurkQueenCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\FeralGhoulLeftArmInjuredWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\MoleratSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\EyeBotSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\FeralGhoulBothArmsInjuredWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\RadScorpionSharedCoreWrappingBehavior.hkx",
            "Actors\\Shared\\Behaviors\\BloodbugSharedCoreWrappingBehavior.hkx",
            };
            return values;
        }

        // arg3 advances by the 0x28 record stride, so it is &entry[0x10]: dereference once and match the interned pointer.
        // Names as spelled in the mod's AnimEventInfo clip-generator column.
        const auto& ClipGenerators()
        {
            static const RE::BSFixedString values[] = {
            // RadHog
            "ChargeStrike",
            "AttackMelee_TuskFierce_Front", "AttackMelee_TuskSwipe_Front",
            "AttackMelee_TuskSwipe_Left", "AttackMelee_TuskSwipe_Right",
            "DynamicAnim_A", "DynamicAnimLooping_A", "DynamicAnimMirrored_A",
            "dodgeBack", "dodgeLeft", "dodgeRight", "evadeLeft", "evadeRight",
            // Snallygaster
            "Attack1", "Attack2", "Attack3", "Attack4", "Attack5", "Attack6", "Attack7",
            "AttackLeft", "AttackRight", "AttackBackward", "AttackBackward2",
            "DynamicAnimA", "FireSingle",
            // ScorchBeast. Two generator names do end in .hkt; that's how the graph declares them.
            "WingSwipeLeft", "WingSwipeRight", "Ground_ChargeForward", "GroundAreaAttackClip",
            "ground_attackWingSwipeLeft90.hkt", "ground_attackWingSwipeRight90.hkt",
            };
            return values;
        }

        // The clip record's field 0 as fed to the r14+0x30 probe, in both basename and full-path spellings.
        const auto& AnimNames()
        {
            static const RE::BSFixedString values[] = {
            "ChargeStrike", "TuskFierce_Front", "TuskSwipe_Front",
            "TuskSwipe_Left", "TuskSwipe_Right", "IdleFlavor01",
            "Actors\\RadHog\\Animations\\ChargeStrike",
            "Actors\\RadHog\\Animations\\TuskFierce_Front",
            "Actors\\RadHog\\Animations\\TuskSwipe_Front",
            "Actors\\RadHog\\Animations\\TuskSwipe_Left",
            "Actors\\RadHog\\Animations\\TuskSwipe_Right",
            "Actors\\RadHog\\Animations\\IdleFlavor01",
            // Snallygaster: generator and animation names coincide.
            "Attack1", "Attack2", "Attack3", "Attack4", "Attack5", "Attack6", "Attack7",
            "AttackLeft", "AttackRight", "AttackBackward", "AttackBackward2",
            "Actors\\Snallygaster\\Animations\\Attack1",
            "Actors\\Snallygaster\\Animations\\AttackLeft",
            // ScorchBeast
            "WingSwipeLeft", "WingSwipeRight", "Ground_ChargeForward", "GroundAreaAttackClip",
            "ground_attackWingSwipeLeft90.hkt", "ground_attackWingSwipeRight90.hkt",
            "Actors\\ScorchBeast\\Animations\\WingSwipeLeft",
            "Actors\\ScorchBeast\\Animations\\Ground_ChargeForward",
            };
            return values;
        }

        // The functor at 0x345890 (vtable RVA 0x2471F80 slot 1) returns 1 on every path, so the walk visits every entry and
        // skips one only at:
        //   0x3458BE  bool 0x6FFFA0(<event name>)                     false => skip
        //   0x3458ED  bool 0x1313B20(store, &subgraphID, clipGen, out) false => skip
        // 0x1313B20 keys on (SubgraphIdentifier, clip-generator name). Record layout: +0x00 clip data, +0x08 bound
        // animation data, +0x10 SubgraphIdentifier, +0x18 event name, +0x20 bool, stride 0x28. Both filters are float-free.
        // The AnimEventInfo file is ASCII-sorted and every entry reaches the first filter, so the Nth call is the Nth line.
        constexpr ids::RuntimeRva kCallEventPredicate{ REL::ID({ 255998, 2193986 }), 0x2C, 0x2E };
        constexpr ids::RuntimeRva kFuncEventPredicate{ REL::ID({ 980685, 2209779 }) };
        constexpr ids::RuntimeRva kCallClipLookup{ REL::ID({ 255998, 2193986 }), 0x5B, 0x5D };
        constexpr ids::RuntimeRva kFuncClipLookup{ REL::ID({ 254964, 2256734 }) };
        constexpr std::uint32_t kMaxFilterLines = 600;

        // 0x1313B20 is a profiler shim for 0x1313BE0, which resolves in three stages:
        //   1. subgraphID -> per-subgraph container (buckets @store+0xA0, count @store+0x84, stride 0x18)
        //   2. [container+0x00] -> a second container (buckets @store+0x40, count @store+0x24)
        //   3. 0x13176E0(container, clipGenName, &out), the name lookup at 0x1313E5B; its test al,al / je fails the call
        // Stage 3 has one call site, so a miss that never reaches it failed at stage 1 or 2.
        constexpr ids::RuntimeRva kCallClipNameLookup{ REL::ID({ 0, 2256735 }), 0, 0x27B };
        constexpr ids::RuntimeRva kFuncClipNameLookup{ REL::ID({ 0, 2256794 }) };
        // OG inlines stage 3 into GetClipInformation; its BSCRC32 hash of the clip name is the
        // nearest call, so OG reports that the lookup was reached, not its result.
        constexpr ids::RuntimeRva kOgCallClipNameHash{ REL::ID({ 1039027, 0 }), 0x18F };

        // Even after stage 3 succeeds, 0x1313BE0 still has to resolve the clip's bound animation:
        //   0x1313E68  rdi = clip record        (null -> fail)
        //   0x1313EEC  append a name into the char buffer at [rsp+0x30]
        //   0x1313EF6  length of that buffer    (0 -> fail)
        //   0x1313F0C  hash it, then probe a store-wide table (buckets @store+0x70, count @store+0x54, chain @store+0x60)
        //   0x1313F6C  only here: r13b=1, out[0]=clip record, out[8]=bound animation data
        // The hash's arg2 is a raw char*, not an interned BSFixedString. No line means the entry failed before this lookup.
        constexpr ids::RuntimeRva kCallAnimKeyHash{ REL::ID({ 1039027, 2256735 }), 0x28E, 0x32C };
        constexpr ids::RuntimeRva kFuncAnimKeyHash{ REL::ID({ 881859, 2267895 }) };

        // Every failure path in that block jumps to 0x1313EF1, past the append at 0x1313EEC, so an empty buffer means the
        // per-container probe at r14+0x30 missed. 0x1313E91 hashes that probe's key (same 0x1658FE0 target); its arg2 is an
        // interned pointer, so match it by identity rather than print it.
        constexpr ids::RuntimeRva kCallRecordKeyHash{ REL::ID({ 1039027, 2256735 }), 0x211, 0x2B1 };

        constexpr ids::RuntimeRva kFuncGetAttackDataMap{ REL::ID({ 972778, 2231087 }) };
        constexpr ids::RuntimeRva kFuncCalculateAnimData{ REL::ID({ 891003, 2243572 }) };
        constexpr ids::RuntimeRva kFuncStartAttack{ REL::ID({ 1179803, 2243562 }) };
        constexpr ids::RuntimeRva kFuncCheckAttack{ REL::ID({ 1428838, 2243564 }) };

        // CombatBehaviorContextMelee: +0x00 candidate BSTArray, +0x18 charge BSTArray,
        // +0x30 ATTACK_TYPE, +0x60 BGSEquipIndex. A BSTArray's size sits 0x10 past its head.
        constexpr std::ptrdiff_t kCtxAttacksSize = 0x10;
        constexpr std::ptrdiff_t kCtxChargeSize = 0x28;
        constexpr std::ptrdiff_t kCtxAttackType = 0x30;
        constexpr std::ptrdiff_t kCtxEquipIndex = 0x60;

        // CombatAttackData+0x00 is the BGSAttackData*; BGSAttackData+0x10 is its BSFixedString event.
        constexpr std::ptrdiff_t kAttackDataEvent = 0x10;

        // StartAttack's first filter skips candidates with attackTime <= 0, and CalculateAnimationData writes attackTime from
        // the resolved clip: a graph that resolves no clip empties the pool before any of the three gates runs.
        constexpr std::ptrdiff_t kCtxAttacksData = 0x00;
        constexpr std::size_t kCombatAttackDataStride = 0x30;
        constexpr std::ptrdiff_t kCadAttackDistance = 0x20;
        constexpr std::ptrdiff_t kCadAttackTime = 0x24;
        constexpr std::uint32_t kMaxCandidates = 32;

        using GetAttackDataMap_t = const void* (*)(const RE::Actor*);
        using CalculateAnimData_t = void (*)(void*);
        using StartAttack_t = const void* (*)(void*, RE::Actor*, RE::Actor*);
        using CheckAttack_t = bool (*)(void*, RE::Actor*, RE::Actor*, const void*);

        std::atomic<std::uintptr_t> g_origGetMap{ 0 };
        std::atomic<std::uintptr_t> g_origCalcAnim{ 0 };
        std::atomic<std::uintptr_t> g_origStartAttack{ 0 };
        std::atomic<std::uintptr_t> g_origCheckAttack{ 0 };

        std::atomic_uint64_t g_lastGather{ 0xFFFFFFFFFFFFFFFFull };
        std::atomic_uint32_t g_startCalls{ 0 };
        std::atomic_uint32_t g_startPicks{ 0 };
        std::atomic_uint32_t g_watchedFor{ 0 };

        // GatherAttackData reaches the actor through TLS; the map hook fires first on the same thread and latches it.
        thread_local bool t_watchedPass = false;

        // The StartAttack hook clears this, calls the original, then reports one line for the whole candidate sweep.
        thread_local bool t_inWatchedStart = false;
        thread_local std::string t_checkLog;

        using GetAttackArray_t = bool (*)(const RE::Actor*, void*);
        using CollectCombatData_t = bool (*)(const RE::TESRace*, std::uint32_t, const void*, void*);

        std::atomic<std::uintptr_t> g_origGetAttackArray{ 0 };
        std::atomic<std::uintptr_t> g_origCollectCombatData{ 0 };
        std::atomic_bool g_reportedKey{ false };

        // Once per actor on combat entry (the equipment-set cache suppresses repeats), before an actor can be selected in the
        // console, so these are capped rather than filtered to the watched actor.
        std::atomic_uint32_t g_pathLines{ 0 };
        constexpr std::uint32_t kMaxPathLines = 400;

        std::uint32_t ReadU32(const void* a_base, std::ptrdiff_t a_offset)
        {
            std::uint32_t value = 0;
            std::memcpy(&value, static_cast<const char*>(a_base) + a_offset, sizeof(value));
            return value;
        }

        const char* AttackEventName(const void* a_candidate)
        {
            if (!a_candidate) {
                return nullptr;
            }
            const RE::BGSAttackData* data = nullptr;
            std::memcpy(&data, a_candidate, sizeof(data));
            if (!data) {
                return nullptr;
            }
            const auto* name = reinterpret_cast<const RE::BSFixedString*>(
                reinterpret_cast<const char*>(data) + kAttackDataEvent);
            return name->c_str();
        }

        bool CollectCombatDataHook(
            const RE::TESRace* a_race, std::uint32_t a_sex, const void* a_subgraphID, void* a_out)
        {
            const auto original =
                reinterpret_cast<CollectCombatData_t>(g_origCollectCombatData.load(std::memory_order_relaxed));

            // Armed before the original runs: the root walk, the functor and both clip lookups run inside this call, so the race
            // is the one identity every nested hook can see. Root names cannot gate: humanoid races share Actors\Character graphs.
            const bool loggingEnabled = DevToolsSettings::Get().LogAttackData();
            const auto raceId = a_race ? a_race->GetFormID() : 0;
            const bool watched = loggingEnabled && IsWatchedRaceObjectId(raceId);
            g_raceOfInterest.store(watched, std::memory_order_relaxed);
            if (watched) {
                // Per enumeration, so entry indices are line numbers in this race's AnimEventInfo file and one race cannot spend
                // the next one's budget.
                g_entryIndex.store(0, std::memory_order_relaxed);
                g_filterLines.store(0, std::memory_order_relaxed);
            }

            const bool ok = original ? original(a_race, a_sex, a_subgraphID, a_out) : false;
            g_raceOfInterest.store(false, std::memory_order_relaxed);

            // Unfiltered: CalculateAnimationData runs once on combat entry and the equipment-set cache skips every later call,
            // so it has already run by the time an actor is selected.
            if (loggingEnabled &&
                g_pathLines.fetch_add(1, std::memory_order_relaxed) < kMaxPathLines) {
                std::uint64_t subgraph = 0;
                if (a_subgraphID) {
                    std::memcpy(&subgraph, a_subgraphID, sizeof(subgraph));
                }
                REX::INFO("AttackSelect   CollectCombatData race=[{:08X}]{} sex={} subgraphID={:#x} -> {}",
                    raceId, watched ? " *WATCHED*" : "", a_sex, subgraph, ok);
            }
            return ok;
        }

        bool GetAttackArrayHook(const RE::Actor* a_actor, void* a_out)
        {
            const auto original =
                reinterpret_cast<GetAttackArray_t>(g_origGetAttackArray.load(std::memory_order_relaxed));
            const bool ok = original ? original(a_actor, a_out) : false;

            // Capped, not filtered: this runs once on combat entry; lines are correlated by form id afterwards.
            if (!DevToolsSettings::Get().LogAttackData() || !a_actor ||
                g_pathLines.fetch_add(1, std::memory_order_relaxed) >= kMaxPathLines) {
                return ok;
            }

            if (!g_reportedKey.exchange(true, std::memory_order_relaxed)) {
                // Print the raw value. The qword here reads 0x1, not a char*, and formatting it as a string access-violates.
                std::uint64_t key = 0;
                std::memcpy(&key,
                    reinterpret_cast<const void*>(
                        REX::FModule::GetExecutingModule().GetBaseAddress() + kAttackClipEventNameGlobal),
                    sizeof(key));
                REX::INFO("AttackSelect   attackTime lookup-key global @RVA {:#x} = {:#x} (raw, not dereferenced)",
                    static_cast<std::uintptr_t>(kAttackClipEventNameGlobal), key);
            }

            std::uint32_t count = 0;
            std::uint32_t capacity = 0;
            const char* data = nullptr;
            if (a_out) {
                count = ReadU32(a_out, kScrapSize);
                capacity = ReadU32(a_out, kScrapCapacity);
                std::memcpy(&data, static_cast<const char*>(a_out) + kScrapData, sizeof(data));
            }

            // Entry pointers are compared, never read through.
            std::string matches;
            int matched = 0;
            const bool sane = ok && data != nullptr && count <= capacity && count <= 4096;
            if (sane) {
                for (std::uint32_t i = 0; i < count && i < 48; ++i) {
                    const void* entry = nullptr;
                    std::memcpy(&entry, data + (i * kIcdStride) + kIcdEventName, sizeof(entry));
                    const char* hit = nullptr;
                    for (const auto& want : WantedEvents()) {
                        const void* wantEntry = nullptr;
                        std::memcpy(&wantEntry, &want, sizeof(wantEntry));
                        if (entry && entry == wantEntry) {
                            hit = want.c_str();  // we interned this Entry* ourselves
                            break;
                        }
                    }
                    if (hit) {
                        ++matched;
                        if (matches.size() < 600) { matches += hit; matches += "  "; }
                    }
                }
            }
            REX::INFO(
                "AttackSelect GetAttackArray [{:08X}] race=[{:08X}] ok={} size={} capacity={} data={} | "
                "matched {} known attack events: {}",
                a_actor->GetFormID(), a_actor->race ? a_actor->race->GetFormID() : 0, ok, count, capacity,
                static_cast<const void*>(data), matched,
                matched ? matches.c_str() : "<no matches in the probe's known-event list>");
            return ok;
        }

        const void* GetAttackDataMapHook(const RE::Actor* a_actor)
        {
            const auto original = reinterpret_cast<GetAttackDataMap_t>(g_origGetMap.load(std::memory_order_relaxed));
            const void* result = original ? original(a_actor) : nullptr;

            const auto watched = AnimEventProbe::WatchedFormID();
            t_watchedPass = DevToolsSettings::Get().LogAttackData() &&
                            a_actor && watched != 0 && a_actor->GetFormID() == watched;

            // Report null only. The scatter-table count offset reads wrong; the gather candidate count is the one to trust.
            if (t_watchedPass && !result) {
                REX::INFO("AttackSelect MAP [{:08X}] is NULL - the NPC base carries no attack data",
                    a_actor->GetFormID());
            }
            return result;
        }

        void CalculateAnimDataHook(void* a_ctx)
        {
            const auto original = reinterpret_cast<CalculateAnimData_t>(g_origCalcAnim.load(std::memory_order_relaxed));
            if (original) {
                original(a_ctx);
            }
            if (!t_watchedPass || !a_ctx) {
                return;
            }

            const auto candidates = ReadU32(a_ctx, kCtxAttacksSize);
            const auto charges = ReadU32(a_ctx, kCtxChargeSize);
            const auto attackType = ReadU32(a_ctx, kCtxAttackType);
            const auto equipIndex = ReadU32(a_ctx, kCtxEquipIndex);

            const std::uint64_t stamp = (static_cast<std::uint64_t>(candidates) << 32) ^
                                        (static_cast<std::uint64_t>(charges) << 16) ^
                                        (static_cast<std::uint64_t>(attackType) << 8) ^ equipIndex;
            if (g_lastGather.exchange(stamp, std::memory_order_relaxed) != stamp) {
                REX::INFO("AttackSelect GATHER candidates={} charge={} type={} equipIdx={}",
                    candidates, charges, attackType, equipIndex);
            }
        }

        bool CheckAttackHook(void* a_ctx, RE::Actor* a_attacker, RE::Actor* a_target, const void* a_candidate)
        {
            const auto original = reinterpret_cast<CheckAttack_t>(g_origCheckAttack.load(std::memory_order_relaxed));
            const bool ok = original ? original(a_ctx, a_attacker, a_target, a_candidate) : false;

            if (t_inWatchedStart && t_checkLog.size() < 400) {
                const char* name = AttackEventName(a_candidate);
                t_checkLog += name ? name : "<unnamed>";
                t_checkLog += ok ? "=OK  " : "=REJECT  ";
            }
            return ok;
        }

        const void* StartAttackHook(void* a_ctx, RE::Actor* a_attacker, RE::Actor* a_target)
        {
            const auto watched = AnimEventProbe::WatchedFormID();
            const bool watching = DevToolsSettings::Get().LogAttackData() &&
                                  a_ctx && a_attacker && watched != 0 &&
                                  a_attacker->GetFormID() == watched;

            t_inWatchedStart = watching;
            t_checkLog.clear();

            const auto original = reinterpret_cast<StartAttack_t>(g_origStartAttack.load(std::memory_order_relaxed));
            const void* picked = original ? original(a_ctx, a_attacker, a_target) : nullptr;

            t_inWatchedStart = false;
            if (!watching) {
                return picked;
            }

            // A single <NONE> means nothing, since working creatures also decline on some ticks. Keep a running tally instead.
            if (g_watchedFor.exchange(watched, std::memory_order_relaxed) != watched) {
                g_startCalls.store(0, std::memory_order_relaxed);
                g_startPicks.store(0, std::memory_order_relaxed);
            }
            const auto calls = g_startCalls.fetch_add(1, std::memory_order_relaxed) + 1;
            if (picked) {
                g_startPicks.fetch_add(1, std::memory_order_relaxed);
            }

            // Recomputes IsTargetWithinStrikeAngle from public accessors instead of hooking it with a guessed signature.
            // Heading: angle.z in radians, 0 = +Y, increasing toward +X, hence atan2(dx, dy).
            float offBy = std::numeric_limits<float>::quiet_NaN();
            float distance = std::numeric_limits<float>::quiet_NaN();
            if (a_target) {
                const auto from = a_attacker->GetPosition();
                const auto to = a_target->GetPosition();
                const float dx = to.x - from.x;
                const float dy = to.y - from.y;
                distance = std::sqrt((dx * dx) + (dy * dy));
                constexpr float kRadToDeg = 57.2957795f;
                float delta = (std::atan2(dx, dy) - a_attacker->data.angle.z) * kRadToDeg;
                while (delta > 180.0f) { delta -= 360.0f; }
                while (delta < -180.0f) { delta += 360.0f; }
                offBy = delta;
            }

            const char* name = AttackEventName(picked);
            const bool interesting = picked || (calls % 16) == 0 || calls == 1;
            if (interesting) {
                // CheckLimbCrippled's inputs, through CommonLibF4 accessors that take only an Actor* and write nothing.
                const auto crippledConditions = RE::CombatFormulas::GetNumCrippledAttackConditions(a_attacker);
                const bool crippled = a_attacker->IsCrippled();
                const auto mobility = a_attacker->GetMobilityCrippled();

                // time=0.0 means no clip resolved for that event, and StartAttack's first filter drops the candidate.
                std::string timings;
                const void* candidateData = nullptr;
                std::memcpy(&candidateData, static_cast<const char*>(a_ctx) + kCtxAttacksData, sizeof(candidateData));
                const auto count = ReadU32(a_ctx, kCtxAttacksSize);
                if (candidateData && count <= kMaxCandidates) {
                    for (std::uint32_t i = 0; i < count; ++i) {
                        const auto* cad = static_cast<const char*>(candidateData) + (i * kCombatAttackDataStride);
                        float attackTime = 0.0f;
                        float attackDistance = 0.0f;
                        std::memcpy(&attackTime, cad + kCadAttackTime, sizeof(attackTime));
                        std::memcpy(&attackDistance, cad + kCadAttackDistance, sizeof(attackDistance));
                        const char* candidateName = AttackEventName(cad);
                        timings += std::format("{}[time={:.3f} dist={:.0f}]  ",
                            candidateName ? candidateName : "<unnamed>", attackTime, attackDistance);
                    }
                } else {
                    timings = std::format("<candidate array unreadable: data={} count={}>",
                        candidateData ? "ok" : "null", count);
                }

                REX::INFO(
                    "AttackSelect StartAttack [{:08X}] calls={} picks={} candidates={} facing off by {:.1f} deg "
                    "at {:.0f} units | crippledAttackConditions={} isCrippled={} mobilityCrippled={} -> {}\n"
                    "                 CLIP TIMING: {}\n"
                    "                 CheckAttack: {}",
                    a_attacker->GetFormID(), calls, g_startPicks.load(std::memory_order_relaxed),
                    count, offBy, distance,
                    crippledConditions, crippled, mobility, name ? name : "<NONE>",
                    timings,
                    t_checkLog.empty() ? "<never called - an earlier gate rejected everything>" : t_checkLog.c_str());
            }
            return picked;
        }

        // Compares pointers against strings interned here, the way the engine matches at 0xF7F7A0, so c_str() is always ours.
        template <std::size_t N>
        const char* MatchInterned(const void* a_entry, const RE::BSFixedString (&a_table)[N])
        {
            if (!a_entry) {
                return nullptr;
            }
            for (const auto& candidate : a_table) {
                const void* want = nullptr;
                std::memcpy(&want, &candidate, sizeof(want));
                if (a_entry == want) {
                    return candidate.c_str();
                }
            }
            return nullptr;
        }

        // Two pointer args, nothing in xmm, return value discarded by the caller (it reads the
        // functor's own bool at [rbp-0x11] instead), so forwarding cannot drop anything.
        using ForEachEventDataFn = void (*)(const void*, void*);
        std::atomic<std::uintptr_t> g_origForEach{ 0 };
        std::atomic_uint32_t g_rootLines{ 0 };

        void ForEachImportantEventDataHook(const void* a_rootName, void* a_functor)
        {
            const auto original = reinterpret_cast<ForEachEventDataFn>(
                g_origForEach.load(std::memory_order_relaxed));
            if (!DevToolsSettings::Get().LogAttackData()) {
                g_rootOfInterest.store(false, std::memory_order_relaxed);
                if (original) {
                    original(a_rootName, a_functor);
                }
                return;
            }

            const char* label = nullptr;
            bool isModRoot = false;
            const void* entry = nullptr;
            if (a_rootName) {
                std::memcpy(&entry, a_rootName, sizeof(entry));
                label = MatchInterned(entry, ModRoots());
                isModRoot = label != nullptr;
                if (!label) {
                    label = MatchInterned(entry, VanillaRoots());
                }
            }

            // Stored unconditionally so a vanilla root clears the previous creature's flag.
            g_rootOfInterest.store(isModRoot, std::memory_order_relaxed);

            // A mod root always logs; others only briefly, so startup enumeration cannot drown the creature.
            const auto seen = g_rootLines.fetch_add(1, std::memory_order_relaxed);
            if (isModRoot || seen < 24) {
                std::uint64_t subgraphID = 0;
                if (a_functor) {
                    std::memcpy(&subgraphID,
                        static_cast<const char*>(a_functor) + kFunctorSubgraphID, sizeof(subgraphID));
                }
                REX::INFO("AttackSelect   ROOT subgraph={:#018x} entry={:#x} {}",
                    subgraphID, reinterpret_cast<std::uintptr_t>(entry),
                    label ? label : "<none of the known roots>");
            }

            // Per root, so entry[N] indexes this root's AnimEventInfo file.
            g_entryIndex.store(0, std::memory_order_relaxed);

            if (original) {
                original(a_rootName, a_functor);
            }
        }

        using EventPredicateFn = bool (*)(const void*);
        using ClipLookupFn = bool (*)(void*, const void*, const char*, void*);
        std::atomic<std::uintptr_t> g_origEventPredicate{ 0 };
        std::atomic<std::uintptr_t> g_origClipLookup{ 0 };

        bool EventPredicateHook(const void* a_eventName)
        {
            const auto original = reinterpret_cast<EventPredicateFn>(
                g_origEventPredicate.load(std::memory_order_relaxed));
            const bool result = original ? original(a_eventName) : false;

            // Counted before either filter can skip, so it equals the line number in the ASCII-sorted AnimEventInfo file.
            const auto index = g_entryIndex.fetch_add(1, std::memory_order_relaxed);
            if (g_raceOfInterest.load(std::memory_order_relaxed) &&
                g_filterLines.fetch_add(1, std::memory_order_relaxed) < kMaxFilterLines) {
                REX::INFO("AttackSelect     entry[{}] isAttackEvent={}", index, result);
            }
            return result;
        }

        bool ClipLookupHook(void* a_store, const void* a_subgraphID, const char* a_clipGen, void* a_out)
        {
            const auto original = reinterpret_cast<ClipLookupFn>(
                g_origClipLookup.load(std::memory_order_relaxed));
            const bool result = original ? original(a_store, a_subgraphID, a_clipGen, a_out) : false;

            if (g_raceOfInterest.load(std::memory_order_relaxed) &&
                g_filterLines.fetch_add(1, std::memory_order_relaxed) < kMaxFilterLines) {
                std::uint64_t subgraphID = 0;
                if (a_subgraphID) {
                    std::memcpy(&subgraphID, a_subgraphID, sizeof(subgraphID));
                }

                // arg3 is &entry[0x10] (0x28 stride), so the interned pointer is one level in; match by identity, never as text.
                const char* clip = nullptr;
                if (reinterpret_cast<std::uintptr_t>(a_clipGen) > 0x10000) {
                    const void* interned = nullptr;
                    std::memcpy(&interned, a_clipGen, sizeof(interned));
                    clip = MatchInterned(interned, ClipGenerators());
                }

                REX::INFO("AttackSelect     entry[{}] clipLookup subgraph={:#018x} clip={} -> {}",
                    g_entryIndex.load(std::memory_order_relaxed) - 1, subgraphID,
                    clip ? clip : "<unmatched>",
                    result ? "FOUND" : "MISS - entry dropped");
            }
            return result;
        }

        using ClipNameLookupFn = bool (*)(void*, const void*, void*);
        std::atomic<std::uintptr_t> g_origClipNameLookup{ 0 };

        bool ClipNameLookupHook(void* a_container, const void* a_clipGen, void* a_out)
        {
            const auto original = reinterpret_cast<ClipNameLookupFn>(
                g_origClipNameLookup.load(std::memory_order_relaxed));
            const bool result = original ? original(a_container, a_clipGen, a_out) : false;

            if (g_raceOfInterest.load(std::memory_order_relaxed) &&
                g_filterLines.fetch_add(1, std::memory_order_relaxed) < kMaxFilterLines) {
                const char* clip = nullptr;
                if (reinterpret_cast<std::uintptr_t>(a_clipGen) > 0x10000) {
                    const void* interned = nullptr;
                    std::memcpy(&interned, a_clipGen, sizeof(interned));
                    clip = MatchInterned(interned, ClipGenerators());
                }
                REX::INFO("AttackSelect       stage3 nameLookup clip={} -> {}",
                    clip ? clip : "<unmatched>", result ? "found" : "NOT REGISTERED");
            }
            return result;
        }

        using AnimKeyHashFn = void* (*)(void*, const char*, std::uint32_t);
        std::atomic<std::uintptr_t> g_origAnimKeyHash{ 0 };
        std::atomic<std::uintptr_t> g_origClipNameHash{ 0 };

        void* ClipNameHashHook(void* a_out, const char* a_key, std::uint32_t a_seed)
        {
            const auto original = reinterpret_cast<AnimKeyHashFn>(
                g_origClipNameHash.load(std::memory_order_relaxed));
            void* const result = original ? original(a_out, a_key, a_seed) : nullptr;

            if (g_raceOfInterest.load(std::memory_order_relaxed) &&
                g_filterLines.fetch_add(1, std::memory_order_relaxed) < kMaxFilterLines) {
                // The key is the clip name's interned entry pointer itself, so match it directly.
                const char* clip = MatchInterned(a_key, ClipGenerators());
                REX::INFO("AttackSelect       stage3 nameLookup clip={} -> reached (OG: result not separable)",
                    clip ? clip : "<unmatched>");
            }
            return result;
        }

        void* AnimKeyHashHook(void* a_out, const char* a_key, std::uint32_t a_seed)
        {
            const auto original = reinterpret_cast<AnimKeyHashFn>(
                g_origAnimKeyHash.load(std::memory_order_relaxed));
            void* const result = original ? original(a_out, a_key, a_seed) : nullptr;

            if (g_raceOfInterest.load(std::memory_order_relaxed) &&
                g_filterLines.fetch_add(1, std::memory_order_relaxed) < kMaxFilterLines) {
                // BSCRC32::GenerateCRC hashes the 8-byte key itself: an interned string-pool entry, never text to read.
                const char* anim = MatchInterned(a_key, AnimNames());
                REX::INFO("AttackSelect       animKey entry[{}] anim={} ptr={:#018x}",
                    g_entryIndex.load(std::memory_order_relaxed) - 1, anim ? anim : "<unmatched>",
                    reinterpret_cast<std::uintptr_t>(a_key));
            }
            return result;
        }

        std::atomic<std::uintptr_t> g_origRecordKeyHash{ 0 };

        void* RecordKeyHashHook(void* a_out, const char* a_key, std::uint32_t a_seed)
        {
            const auto original = reinterpret_cast<AnimKeyHashFn>(
                g_origRecordKeyHash.load(std::memory_order_relaxed));
            void* const result = original ? original(a_out, a_key, a_seed) : nullptr;

            if (g_raceOfInterest.load(std::memory_order_relaxed) &&
                g_filterLines.fetch_add(1, std::memory_order_relaxed) < kMaxFilterLines) {
                const char* asAnim = MatchInterned(a_key, AnimNames());
                const char* asClip = MatchInterned(a_key, ClipGenerators());
                REX::INFO("AttackSelect       recordKey entry[{}] anim={} clip={} ptr={:#018x}",
                    g_entryIndex.load(std::memory_order_relaxed) - 1,
                    asAnim ? asAnim : "<no>", asClip ? asClip : "<no>",
                    reinterpret_cast<std::uintptr_t>(a_key));
            }
            return result;
        }

        // Refuses on any mismatch: the E8 encoding and its target are both verified before a byte is written, so the worst
        // case is no hook.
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
                REX::ERROR("AttackSelect REFUSING {} - RVA {:#x} holds {:#04x}, expected E8 (call rel32)",
                    a_label, a_callRVA, opcode);
                return false;
            }

            std::int32_t rel = 0;
            std::memcpy(&rel, reinterpret_cast<const void*>(site + 1), sizeof(rel));
            const auto targetRVA = a_callRVA + 5 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(rel));
            if (targetRVA != a_expectedTargetRVA) {
                REX::ERROR(
                    "AttackSelect REFUSING {} - call at RVA {:#x} targets {:#x}, measured {:#x}. "
                    "This is not the runtime these addresses were measured on.",
                    a_label, a_callRVA, targetRVA, a_expectedTargetRVA);
                return false;
            }

            // Stored before the call is patched: the probe can be installed mid-game, and the hook skips a null original.
            a_original.store(base + targetRVA, std::memory_order_relaxed);
            REL::GetTrampoline().write_call<5>(site, reinterpret_cast<std::uintptr_t>(a_hook));
            REX::INFO("AttackSelect hooked {} (call at RVA {:#x} -> {:#x})", a_label, a_callRVA, targetRVA);
            return true;
        }
    }

    bool AttackSelectProbe::IsWatchedRace(std::uint32_t a_raceFormId)
    {
        return IsWatchedRaceObjectId(a_raceFormId);
    }

    void AttackSelectProbe::Install()
    {
        if (g_origGetMap.load(std::memory_order_relaxed) != 0) {
            return;
        }

        if (!ids::CallSitesMeasured()) {
            REX::INFO("AttackSelect probe disabled on runtime {}; call-site hooks need OG 1.10.163, NG 1.10.984 or AE 1.11.221+",
                REX::FModule::GetExecutingModule().GetFileVersion().string());
            return;
        }

        REL::GetTrampoline().create(512);


        HookCallSite(kCallGetAttackDataMap, kFuncGetAttackDataMap,
            reinterpret_cast<void*>(&GetAttackDataMapHook), g_origGetMap, "Actor::GetAttackDataMap");
        HookCallSite(kCallCalculateAnimData, kFuncCalculateAnimData,
            reinterpret_cast<void*>(&CalculateAnimDataHook), g_origCalcAnim, "GatherAttackData tail");
        HookCallSite(kCallStartAttack, kFuncStartAttack,
            reinterpret_cast<void*>(&StartAttackHook), g_origStartAttack, "CombatBehaviorContextMelee::StartAttack");
        HookCallSite(kCallCheckAttack, kFuncCheckAttack,
            reinterpret_cast<void*>(&CheckAttackHook), g_origCheckAttack, "CombatBehaviorContextMelee::CheckAttack");
        HookCallSite(kCallGetAttackArray, kFuncGetAttackArray,
            reinterpret_cast<void*>(&GetAttackArrayHook), g_origGetAttackArray, "Actor::GetAttackArray");
        HookCallSite(kCallCollectCombatData, kFuncCollectCombatData,
            reinterpret_cast<void*>(&CollectCombatDataHook), g_origCollectCombatData,
            "InteractionUtils::CollectCombatData");
        HookCallSite(kCallForEachEventData, kFuncForEachEventData,
            reinterpret_cast<void*>(&ForEachImportantEventDataHook), g_origForEach,
            "AnimationEventLookup::ForEachImportantEventData");
        HookCallSite(kCallForEachEventData2, kFuncForEachEventData,
            reinterpret_cast<void*>(&ForEachImportantEventDataHook), g_origForEach,
            "AnimationEventLookup::ForEachImportantEventData (site 2)");
        HookCallSite(kCallEventPredicate, kFuncEventPredicate,
            reinterpret_cast<void*>(&EventPredicateHook), g_origEventPredicate,
            "functor filter 1: isAttackEvent");
        HookCallSite(kCallClipLookup, kFuncClipLookup,
            reinterpret_cast<void*>(&ClipLookupHook), g_origClipLookup,
            "functor filter 2: clip lookup");
        if (REX::FModule::IsRuntimeOG()) {
            HookCallSite(kOgCallClipNameHash, kFuncAnimKeyHash,
                reinterpret_cast<void*>(&ClipNameHashHook), g_origClipNameHash,
                "clip store stage 3: name lookup (inlined on OG; its key hash)");
        } else {
            HookCallSite(kCallClipNameLookup, kFuncClipNameLookup,
                reinterpret_cast<void*>(&ClipNameLookupHook), g_origClipNameLookup,
                "clip store stage 3: name lookup");
        }
        HookCallSite(kCallAnimKeyHash, kFuncAnimKeyHash,
            reinterpret_cast<void*>(&AnimKeyHashHook), g_origAnimKeyHash,
            "clip store stage 4: bound-animation key");
        HookCallSite(kCallRecordKeyHash, kFuncAnimKeyHash,
            reinterpret_cast<void*>(&RecordKeyHashHook), g_origRecordKeyHash,
            "clip store stage 3.5: clip-record key into the per-subgraph table");

        REX::INFO("AttackSelect probe installed");
    }
}
