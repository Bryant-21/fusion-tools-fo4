#pragma once

#include "pch.h"

namespace fusiontools {
    namespace actorlab {
        nlohmann::json Summary(const RE::TESForm* form);
        nlohmann::json Conditions(RE::Actor* subject, const nlohmann::json& request);
        nlohmann::json Subgraphs(RE::Actor* actor);
        nlohmann::json Inventory(RE::Actor* actor, const nlohmann::json& request, bool modify);
    }
    class ActorLab {
    public:
        static nlohmann::json Handle(const nlohmann::json& request);
        static void Poll();
        static void Reset(bool keepSnapshots = false);
        static bool IsRecording(std::uint32_t actorID);
        static void Record(std::uint32_t actorID, std::string_view kind, nlohmann::json data);
        static void GraphEvent(const void* manager, const RE::BSAnimationGraphEvent& event);
        static std::optional<nlohmann::json> Command(std::string_view command);
    };
}
