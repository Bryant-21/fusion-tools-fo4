#include "FliesProbe.h"

#include "pch.h"

#include <RE/C/ConsoleLog.h>
#include <RE/P/ProcessLists.h>
#include <RE/T/TESDataHandler.h>
#include <RE/T/TESRace.h>

#include <cmath>

namespace fusiontools {
    namespace {
        constexpr std::uint32_t kFliesBit = 1u << 7;

        constexpr std::uint32_t kFlyingRaceID = 0x019D95;
        constexpr const char* kFlyingRacePlugin = "SeventySix.esm";
        constexpr std::uint32_t kGroundRaceID = 0x000900;
        constexpr const char* kGroundRacePlugin = "B21_TalesFromAppalachia.esm";

        struct Sample {
            RE::NiPoint3 position{};
            std::chrono::steady_clock::time_point when{};
        };

        std::unordered_map<std::uint32_t, Sample> g_lastSample;

        void Emit(const std::string& a_line)
        {
            REX::INFO("{}", a_line);
            if (auto* console = RE::ConsoleLog::GetSingleton()) {
                console->PrintLine("%s", a_line.c_str());
            }
        }

        RE::TESRace* LookupRace(std::uint32_t a_id, const char* a_plugin)
        {
            auto* handler = RE::TESDataHandler::GetSingleton();
            return handler ? handler->LookupForm<RE::TESRace>(a_id, a_plugin) : nullptr;
        }

        RE::TESRace* FlyingRace() { return LookupRace(kFlyingRaceID, kFlyingRacePlugin); }
        RE::TESRace* GroundRace() { return LookupRace(kGroundRaceID, kGroundRacePlugin); }

        // Both races: a beast repointed by F8 no longer matches the flying race and would drop out of the report.
        std::vector<RE::Actor*> LoadedBeasts()
        {
            std::vector<RE::Actor*> result;
            auto* lists = RE::ProcessLists::GetSingleton();
            const auto* flying = FlyingRace();
            const auto* ground = GroundRace();
            if (!lists || !flying) {
                return result;
            }
            for (const auto* bucket : lists->allProcesss) {
                if (!bucket) {
                    continue;
                }
                for (const auto& handle : *bucket) {
                    auto actor = handle.get();
                    if (actor && (actor->race == flying || (ground && actor->race == ground))) {
                        result.push_back(actor.get());
                    }
                }
            }
            return result;
        }

        std::string RaceLabel(const RE::TESRace* a_race)
        {
            if (!a_race) {
                return "<none>";
            }
            const auto* editorID = a_race->GetFormEditorID();
            const auto flags = static_cast<std::uint32_t>(a_race->data.flags);
            return std::format(
                "{} 0x{:08X} Flies={}",
                editorID ? editorID : "<unnamed>",
                flags,
                (flags & kFliesBit) ? "SET" : "clear");
        }
    }

    void FliesProbe::ToggleRaceFlag()
    {
        auto* race = FlyingRace();
        if (!race) {
            Emit(std::format(
                "[Flies] ScorchBeastRace ({:06X}, {}) did not resolve — is the plugin loaded?",
                kFlyingRaceID,
                kFlyingRacePlugin));
            return;
        }

        const auto before = static_cast<std::uint32_t>(race->data.flags);
        race->data.flags = static_cast<std::int32_t>(before ^ kFliesBit);
        Emit(std::format(
            "[Flies] race-wide 0x{:08X} -> {}", before, RaceLabel(race)));
        // Movement is measured from here, so the flip and the baseline cannot drift apart.
        Report();
    }

    void FliesProbe::ToggleNearestActorRace()
    {
        auto* flying = FlyingRace();
        auto* ground = GroundRace();
        if (!flying || !ground) {
            Emit(std::format(
                "[Flies] per-actor swap needs both races: flying={} ground={}",
                flying ? "ok" : "MISSING",
                ground ? "ok" : "MISSING (is B21_TalesFromAppalachia.esm enabled?)"));
            return;
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return;
        }

        RE::Actor* nearest = nullptr;
        float nearestRange = std::numeric_limits<float>::max();
        for (auto* actor : LoadedBeasts()) {
            const auto range = actor->GetPosition().GetDistance(player->GetPosition());
            if (range < nearestRange) {
                nearestRange = range;
                nearest = actor;
            }
        }
        if (!nearest) {
            Emit("[Flies] no loaded beast to swap.");
            return;
        }

        auto* target = (nearest->race == ground) ? flying : ground;
        // A direct pointer write, not SetRace: SetRace reloads the 3D (an ARMA renders only for races in its own list) and
        // tears down the effect driving the beast.
        Emit(std::format(
            "[Flies] per-actor 0x{:08X}: {} -> {}",
            nearest->GetFormID(),
            RaceLabel(nearest->race),
            RaceLabel(target)));
        nearest->race = target;
        Report();
    }

    void FliesProbe::Report()
    {
        const auto beasts = LoadedBeasts();
        Emit(std::format(
            "[Flies] report: flying={} | ground={} | {} loaded beast(s)",
            RaceLabel(FlyingRace()),
            RaceLabel(GroundRace()),
            beasts.size()));
        if (beasts.empty()) {
            return;
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto now = std::chrono::steady_clock::now();
        for (auto* actor : beasts) {
            const auto id = actor->GetFormID();
            const auto position = actor->GetPosition();

            std::string movement = "no baseline";
            if (const auto previous = g_lastSample.find(id); previous != g_lastSample.end()) {
                // Horizontal only: vertical travel is the flight clip, not ground pathing.
                const auto dx = position.x - previous->second.position.x;
                const auto dy = position.y - previous->second.position.y;
                const auto elapsed =
                    std::chrono::duration<float>(now - previous->second.when).count();
                const auto moved = std::sqrt(dx * dx + dy * dy);
                movement = std::format(
                    "moved={:.1f}u over {:.1f}s ({:.0f} u/s)",
                    moved,
                    elapsed,
                    elapsed > 0.0f ? moved / elapsed : 0.0f);
            }
            g_lastSample[id] = Sample{ .position = position, .when = now };

            Emit(std::format(
                "[Flies]   0x{:08X} race={} pos=({:.0f}, {:.0f}, {:.0f}) {} rangeToPlayer={:.0f} "
                "inCombat={}",
                id,
                actor->race ? RaceLabel(actor->race) : "<none>",
                position.x,
                position.y,
                position.z,
                movement,
                player ? position.GetDistance(player->GetPosition()) : -1.0f,
                actor->IsInCombat() ? "yes" : "no"));
        }
    }
}
