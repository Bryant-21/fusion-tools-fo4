#include "pch.h"

#include "AnimEventProbe.h"
#include "ActorLab.h"

#include "DevToolsSettings.h"
#include "LocomotionProbe.h"

#include <RE/P/ProcessLists.h>
#include <RE/T/TESHitEvent.h>

namespace fusiontools {
    namespace {
        using NotifyFn = bool (*)(RE::IAnimationGraphManagerHolder*, const RE::BSFixedString&);

        // IAnimationGraphManagerHolder sits at +0x048 in TESObjectREFR, so its virtuals receive that subobject, not the reference.
        constexpr std::ptrdiff_t kHolderOffset = 0x048;

        // VTABLE::Actor[5] is the IAnimationGraphManagerHolder base; its slot 1, NotifyAnimationGraphImpl, carries every
        // engine-sent animation event into the graph. Index 4 is BSTEventSink<BGSInventoryListEvent>: hooked there, an
        // inventory event is read as a BSFixedString and access-violates on cell load.
        constexpr std::size_t kHolderVTableIndex = 5;
        constexpr std::size_t kNotifyVFuncIndex = 1;

        std::atomic<std::uintptr_t> g_original{ 0 };
        std::atomic_uint64_t g_sequence{ 0 };
        std::atomic_bool g_everFired{ false };

        // The console clears its pick ref when it closes, so latch the last selection to keep watching after that.
        std::atomic_uint32_t g_watched{ 0 };
        std::atomic_uint64_t g_pollTick{ 0 };
        // Non-zero while the panel's spawn is watched, so a stale prid cannot steal the watch back.
        std::atomic_uint32_t g_watchBase{ 0 };
        std::atomic_uint32_t g_pinMisses{ 0 };
        constexpr std::uint32_t kPinGraceMisses = 8;

        // Walks the process lists: call only from the throttled poll, never per animation event.
        std::uint32_t ResolveNewestSpawn(std::uint32_t a_baseFormID)
        {
            auto* lists = RE::ProcessLists::GetSingleton();
            if (!lists || a_baseFormID == 0) {
                return 0;
            }
            std::uint32_t newest = 0;
            for (const auto* bucket : lists->allProcesss) {
                if (!bucket) {
                    continue;
                }
                for (const auto& handle : *bucket) {
                    auto actor = handle.get();
                    if (!actor) {
                        continue;
                    }
                    const auto* base = actor->GetNPC();
                    if (base && base->GetFormID() == a_baseFormID &&
                        actor->GetFormID() > newest) {
                        newest = actor->GetFormID();
                    }
                }
            }
            return newest;
        }
        // The key includes the actor: an item hash alone stays silent when the watch moves to an actor holding the same items.
        std::atomic_uint64_t g_lastWeaponPair{ 0xFFFFFFFFFFFFFFFFull };
        std::atomic_uint64_t g_lastRacePair{ 0xFFFFFFFFFFFFFFFFull };

        class PlayerHitSink final : public RE::BSTEventSink<RE::TESHitEvent> {
        public:
            RE::BSEventNotifyControl ProcessEvent(
                const RE::TESHitEvent& a_event,
                RE::BSTEventSource<RE::TESHitEvent>*) override
            {
                if (!DevToolsSettings::Get().LogAttackData()) {
                    return RE::BSEventNotifyControl::kContinue;
                }
                // Actor hit events may defer these pointers until their handles are resolved.
                auto targetRef = a_event.target;
                auto causeRef = a_event.cause;
                if (a_event.usesHitData) {
                    if (!targetRef) {
                        targetRef = a_event.hitData.target.get();
                    }
                    if (!causeRef) {
                        causeRef = a_event.hitData.aggressor.get();
                    }
                }
                const auto target = targetRef ? targetRef->GetFormID() : 0;
                const auto cause = causeRef ? causeRef->GetFormID() : 0;
                if (target != 0x14 && cause != 0x14) {
                    return RE::BSEventNotifyControl::kContinue;
                }
                REX::INFO("Hit target=[{:08X}] cause=[{:08X}] source=[{:08X}] projectile=[{:08X}] usesHitData={}",
                    target, cause, a_event.sourceFormID, a_event.projectileFormID, a_event.usesHitData);
                if (a_event.usesHitData) {
                    const auto& hit = a_event.hitData;
                    REX::INFO("HitData target=[{:08X}] weapon=[{:08X}] ammo=[{:08X}] healthDamage={:.3f} totalDamage={:.3f} stagger={} pushBack={:.3f} flags=0x{:08X}",
                        target, hit.weapon.object ? hit.weapon.object->GetFormID() : 0,
                        hit.ammo ? hit.ammo->GetFormID() : 0, hit.healthDamage, hit.totalDamage,
                        hit.stagger.underlying(), hit.pushBack, hit.flags.underlying());
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        bool NotifyAnimationGraphImplHook(
            RE::IAnimationGraphManagerHolder* a_holder,
            const RE::BSFixedString& a_eventName)
        {
            const auto original = reinterpret_cast<NotifyFn>(g_original.load(std::memory_order_relaxed));
            const bool handled = original ? original(a_holder, a_eventName) : false;

            if (!a_holder) {
                return handled;
            }
            const auto* labReference = reinterpret_cast<const RE::TESObjectREFR*>(
                reinterpret_cast<std::uintptr_t>(a_holder) - kHolderOffset);
            if (ActorLab::IsRecording(labReference->GetFormID()))
                ActorLab::Record(labReference->GetFormID(), "Animation sent", {{"event", a_eventName.c_str()}, {"accepted", handled}});

            auto& settings = DevToolsSettings::Get();
            const bool logAnimationEvents = settings.LogAnimationEvents();
            const bool logAttackData = settings.LogAttackData();
            const bool logLocomotion = settings.LogLocomotion();
            if (!logAnimationEvents && !logAttackData && !logLocomotion) {
                return handled;
            }

            auto* refr = reinterpret_cast<RE::TESObjectREFR*>(
                reinterpret_cast<std::uintptr_t>(a_holder) - kHolderOffset);
            const char* name = a_eventName.empty() ? "<empty>" : a_eventName.c_str();

            if (logAttackData && refr->GetFormID() == 0x14) {
                std::string lower{ name };
                std::transform(lower.begin(), lower.end(), lower.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower.find("stagger") != std::string::npos ||
                    lower.find("knock") != std::string::npos ||
                    lower.find("getup") != std::string::npos ||
                    lower.find("recoil") != std::string::npos) {
                    REX::INFO("PlayerReaction {} -> {}", name, handled ? "accepted" : "REFUSED");
                }
            }

            if (logAnimationEvents && !g_everFired.exchange(true, std::memory_order_relaxed)) {
                REX::INFO("AnimEvent hook is LIVE - first event '{}' on [{:08X}]", name, refr->GetFormID());
            }

            // Case-insensitive stems: the engine sends MoveStart/MoveStop while graphs declare moveStart*, walkStart, runStart
            // and sprintStart.
            static constexpr std::string_view kGaitStems[] = {
                "movestart", "movestop", "walkstart", "runstart", "jogstart",
                "sprintstart", "turnleft", "turnright", "locomotion",
            };
            const auto IsLocomotionHandshake = [](const char* a_name) {
                if (!a_name) {
                    return false;
                }
                std::string lower{ a_name };
                std::transform(lower.begin(), lower.end(), lower.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                for (const auto stem : kGaitStems) {
                    if (lower.find(stem) != std::string::npos) {
                        return true;
                    }
                }
                return false;
            };

            // Run before the console-pick gate: this call site fires for every animating actor, and Sample gates and throttles itself.
            if (logLocomotion) {
                LocomotionProbe::Sample(refr);
            }

            if (!logAnimationEvents && !logAttackData) {
                return handled;
            }

            // Logged for every sampled-race actor: Actor::moveMode tracks ActorPackage::preferredSpeed, not the gait the graph
            // plays, so the graph's accept/refuse answer is the only reliable gait signal.
            if (logAnimationEvents) {
                if (auto* actor = refr->As<RE::Actor>(); actor) {
                    auto* race = actor->race;
                    if (LocomotionProbe::IsSampledRace(race ? race->GetFormID() : 0)) {
                        // Every event, not just the stems: creature graphs may name gait transitions outside FO4's human vocabulary.
                        REX::INFO("Ev [{:08X}] race={:08X} {} -> {}{}", refr->GetFormID(),
                            race ? race->GetFormID() : 0, name,
                            handled ? "accepted" : "REFUSED",
                            IsLocomotionHandshake(name) ? "  gait" : "");
                    }
                }
            }

            // prid sets the console's current ref; a crosshair click sets the pick ref. Resolving either takes the handle-manager
            // lock, and this hook runs per event on several threads: polling it every call hangs the game.
            if ((g_pollTick.fetch_add(1, std::memory_order_relaxed) & 0x3F) == 0) {
                const auto pinnedBase = g_watchBase.load(std::memory_order_relaxed);
                const auto spawned = ResolveNewestSpawn(pinnedBase);
                if (spawned != 0) {
                    g_pinMisses.store(0, std::memory_order_relaxed);
                    const auto previous =
                        g_watched.exchange(spawned, std::memory_order_relaxed);
                    if (logAnimationEvents && previous != spawned) {
                        REX::INFO(
                            "AnimEvent now watching spawned [{:08X}] (base {:08X})",
                            spawned,
                            pinnedBase);
                    }
                } else {
                    // Not on the first miss: a just-spawned actor takes a moment to reach the process lists.
                    if (pinnedBase != 0 &&
                        g_pinMisses.fetch_add(1, std::memory_order_relaxed) >= kPinGraceMisses) {
                        g_watchBase.store(0, std::memory_order_relaxed);
                        if (logAnimationEvents) {
                            REX::INFO("AnimEvent spawn pin released; back to console selection");
                        }
                    } else if (pinnedBase != 0) {
                        return handled;
                    }
                    auto handle = RE::Console::GetCurrentPickREFR();
                    if (!handle) {
                        handle = RE::Console::GetPickRef();
                    }
                    if (auto selected = handle.get(); selected) {
                        g_watched.store(selected->GetFormID(), std::memory_order_relaxed);
                    }
                }
            }

            const auto watched = g_watched.load(std::memory_order_relaxed);
            if (watched == 0 || refr->GetFormID() != watched) {
                return handled;
            }

            // Actor::GetEquippedItem(BGSEquipIndex{0}) reads 0 for creature unarmed weapons, even on vanilla Mirelurks, so read
            // the AI process's equipped list instead.
            if (logAttackData) {
                if (auto* actor = refr->As<RE::Actor>(); actor) {
                    std::uint64_t stamp = 0;
                    std::string held;
                    auto* proc = actor->currentProcess;
                    auto* mid = proc ? proc->middleHigh : nullptr;
                    if (!proc) {
                        held = "<no currentProcess>";
                        stamp = 1;
                    } else if (!mid) {
                        held = "<no middleHigh>";
                        stamp = 2;
                    } else {
                    // Don't take equippedItemsLock: try_lock() writes a thread id, and CommonLibF4's offsets are from 1.10.163. At a
                    // wrong offset that write corrupts an engine field, while a read only returns a wrong value (a torn read shows up as
                    // a bogus form id).
                        using EquippedSize = decltype(mid->equippedItems)::size_type;
                        constexpr EquippedSize kMaxPlausible = 8;
                        const EquippedSize count = mid->equippedItems.size();
                        if (count > kMaxPlausible) {
                            held = std::format("<implausible equippedItems count {} - offsets do not "
                                               "match this runtime, reading nothing>", count);
                            stamp = 4;
                        } else if (count == 0) {
                            held = "<empty equippedItems - UNVERIFIED, needs a working-creature control>";
                            stamp = 3;
                        } else {
                            for (EquippedSize i = 0; i < count; ++i) {
                                const auto& eq = mid->equippedItems[i];
                                const auto formID = eq.item.object ? eq.item.object->GetFormID() : 0;
                                const auto slotID = eq.equipSlot ? eq.equipSlot->GetFormID() : 0;
                                stamp = (stamp ^ formID) * 1099511628211ull;
                                stamp = (stamp ^ slotID) * 1099511628211ull;
                                held += std::format("[{:08X}] slot [{:08X}]  ", formID, slotID);
                            }
                        }
                    }
                    const std::uint64_t pair =
                        (static_cast<std::uint64_t>(refr->GetFormID()) << 32) ^ stamp;
                    if (!held.empty() && g_lastWeaponPair.exchange(pair, std::memory_order_relaxed) != pair) {
                        REX::INFO("AnimEvent   HELD on [{:08X}]: {}", refr->GetFormID(), held);
                    }

                // Read the runtime attack table, which combat picks from, not the RACE record's ATKD rows.
                    if (auto* race = actor->race; race) {
                        const std::uint64_t racePair =
                            (static_cast<std::uint64_t>(refr->GetFormID()) << 32) | race->GetFormID();
                        if (g_lastRacePair.exchange(racePair, std::memory_order_relaxed) != racePair) {
                            auto* adf = static_cast<RE::BGSAttackDataForm*>(race);
                            auto* map = adf->attackDataMap.get();
                            if (!map) {
                                REX::INFO("AnimEvent   race [{:08X}] on [{:08X}] has NO attack data map",
                                    race->GetFormID(), refr->GetFormID());
                            } else {
                                std::size_t count = 0;
                                std::string names;
                                for (auto& entry : map->attackDataMap) {
                                    ++count;
                                    if (names.size() < 400 && entry.first.c_str()) {
                                        names += entry.first.c_str();
                                        names += ' ';
                                    }
                                }
                                REX::INFO("AnimEvent   race [{:08X}] on [{:08X}] attack map has {} entries: {}",
                                    race->GetFormID(), refr->GetFormID(), count, names);
                            }
                        }
                    }
                }
            }

            if (logAnimationEvents) {
                REX::INFO(
                    "AnimEvent #{} [{:08X}] {} -> {}",
                    g_sequence.fetch_add(1, std::memory_order_relaxed),
                    refr->GetFormID(),
                    name,
                    handled ? "accepted" : "REFUSED");
            }

            return handled;
        }

        // Clip-generator triggers travel graph -> game: BSAnimationGraphManager is the BSTEventSink<BSAnimationGraphEvent>,
        // so slot 1 of that sink vtable sees every event a graph raises.
        using ProcessGraphEventFn = RE::BSEventNotifyControl (*)(
            RE::BSTEventSink<RE::BSAnimationGraphEvent>*,
            const RE::BSAnimationGraphEvent&,
            RE::BSTEventSource<RE::BSAnimationGraphEvent>*);

        std::atomic<std::uintptr_t> g_origGraphEvent{ 0 };
        std::atomic_uint64_t g_graphSequence{ 0 };

        // Combat timing tags only: footsteps and locomotion from every actor would bury them.
        constexpr const char* kTimingTags[] = {
            "HitFrame",
            "preHitFrame",
            "WeaponSwing",
            "WeaponSweepAttackStart",
            "WeaponSweepAttackStop",
            "AreaAttackStart",
            "attackStop",
            "attackEnd",
            "attackWinStart",
            "attackWinEnd",
            "ReturnToDefault",
            "ReturnToDefaultFast",
            "weaponFire",
            "reloadStart",
            "reloadComplete",
            "reloadEnd",
            "boltChargeStart",
            "boltChargeEnd",
        };

        bool IsTimingTag(const char* a_tag)
        {
            if (!a_tag) {
                return false;
            }
            for (const auto* candidate : kTimingTags) {
                if (_stricmp(candidate, a_tag) == 0) {
                    return true;
                }
            }
            return false;
        }

        RE::BSEventNotifyControl ProcessGraphEventHook(
            RE::BSTEventSink<RE::BSAnimationGraphEvent>* a_sink,
            const RE::BSAnimationGraphEvent& a_event,
            RE::BSTEventSource<RE::BSAnimationGraphEvent>* a_source)
        {
            ActorLab::GraphEvent(a_sink, a_event);
            if (DevToolsSettings::Get().LogAnimationEvents()) {
                const char* tag = a_event.tag.empty() ? nullptr : a_event.tag.c_str();
                if (IsTimingTag(tag)) {
                    // Print holder raw; never dereference it.
                    REX::INFO("GraphEvent #{} holder={:#x} RAISED '{}'",
                        g_graphSequence.fetch_add(1, std::memory_order_relaxed),
                        a_event.holderID,
                        tag);
                }
            }

            const auto original = reinterpret_cast<ProcessGraphEventFn>(
                g_origGraphEvent.load(std::memory_order_relaxed));
            return original ? original(a_sink, a_event, a_source)
                            : RE::BSEventNotifyControl::kContinue;
        }

        void InstallGraphEventProbe()
        {
            if (g_origGraphEvent.load(std::memory_order_relaxed) != 0) {
                return;
            }
            REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE::BSAnimationGraphManager[0] };
            g_origGraphEvent.store(
                vtbl.write_vfunc(1, &ProcessGraphEventHook),
                std::memory_order_relaxed);
            REX::INFO("GraphEvent probe installed");
        }
    }

    void AnimEventProbe::WatchBaseForm(std::uint32_t a_baseFormID)
    {
        g_watchBase.store(a_baseFormID, std::memory_order_relaxed);
        g_pinMisses.store(0, std::memory_order_relaxed);
        if (a_baseFormID != 0 && DevToolsSettings::Get().LogAnimationEvents()) {
            REX::INFO("AnimEvent pinned to newest spawn of base {:08X}", a_baseFormID);
        }
    }

    void AnimEventProbe::Install()
    {
        if (g_original.load(std::memory_order_relaxed) != 0) {
            return;
        }

        REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE::Actor[kHolderVTableIndex] };
        g_original.store(
            vtbl.write_vfunc(kNotifyVFuncIndex, &NotifyAnimationGraphImplHook),
            std::memory_order_relaxed);

        REX::INFO("FusionTools AnimEventProbe installed");

        InstallGraphEventProbe();
        static PlayerHitSink hitSink;
        RE::TESHitEvent::GetEventSource()->RegisterSink(&hitSink);
        REX::INFO("Hit probe v2 installed: resolves actor handles; logs player incoming/outgoing hits and hit-reaction events");
    }

    void AnimEventProbe::SetEnabled(bool a_enabled)
    {
        DevToolsSettings::Get().SetLogAnimationEvents(a_enabled);
    }

    bool AnimEventProbe::IsEnabled()
    {
        return DevToolsSettings::Get().LogAnimationEvents();
    }

    std::uint32_t AnimEventProbe::WatchedFormID()
    {
        return g_watched.load(std::memory_order_relaxed);
    }

    std::uint32_t AnimEventProbe::WatchedBaseFormID()
    {
        return g_watchBase.load(std::memory_order_relaxed);
    }
}
