#include "fusionframework/Paths.h"
#include "ActorLab.h"
#include "ActorLabModel.h"
#include "AnimEventProbe.h"
#include "DevToolsService.h"
#include "GameText.h"
#include "WeaponGraphProbe.h"
#include "ui/Model.h"
#include "ui/UiText.h"

#include <RE/T/TESHitEvent.h>
#include <RE/B/BSAnimationGraphManager.h>
#include <cmath>
#include <ShlObj.h>

namespace fusiontools {
    namespace actorlab {
        Json Summary(const RE::TESForm* form) {
            if (!form) return nullptr;
            const auto* fullName = form->As<RE::TESFullName>();
            const auto* file = form->GetFile(0);
            return {{"formID", std::format("{:08X}", form->GetFormID())},
                {"name", SafeText(fullName ? fullName->GetFullName() : nullptr)},
                {"editorID", DevToolsService::LookupEditorID(form)}, {"plugin", file ? file->filename : ""}};
        }
    }

    namespace {
        using namespace actorlab;
        using Clock = std::chrono::steady_clock;
        RE::ObjectRefHandle pinned;
        std::atomic_uint32_t pinnedID{};
        std::atomic_bool recording{};
        std::atomic<const void*> graphSink{};
        std::mutex eventsMutex;
        std::deque<Json> events;
        std::uint64_t eventSequence = 0, droppedEvents = 0;
        const auto epoch = Clock::now();
        Json latest = Json::object(), inventory = Json::object(), conditions = Json::object(), omods = Json::object(), subgraphs = Json::object();
        Json snapshotA, snapshotB, differences = Json::array();
        Json recipes = Json::object(), runningSteps = Json::array(), recipeResults = Json::array();
        std::string runningName;
        std::size_t nextStep = 0;
        Clock::time_point nextStepAt{}, subscribedUntil{};
        bool recipesLoaded = false;
        Json initialTransform;
        struct Variable { std::string name, type; Json value, original; std::deque<float> history; Clock::time_point changedAt{}; };
        std::vector<Variable> variables;
        Json previousState, lastAction;

        Json Result(bool success, std::string message) {
            return {{"action", "actorLabAction"}, {"success", success}, {"message", std::move(message)}};
        }

        std::filesystem::path Directory() {
            return fusionframework::paths::DataDir("FusionTools_ActorLab");
        }

        void LoadRecipes() {
            if (std::exchange(recipesLoaded, true)) return;
            const auto directory = Directory();
            if (directory.empty()) return;
            std::ifstream file(directory / "recipes.json");
            if (!file) return;
            auto data = Json::parse(file, nullptr, false);
            if (data.is_object()) for (const auto& [name, steps] : data.items())
                if (name.size() <= 80 && ValidateRecipe(steps).empty()) recipes[name] = steps;
        }

        RE::NiPointer<RE::TESObjectREFR> Resolve() {
            auto reference = pinned.get();
            if (!reference || reference->GetFormID() != pinnedID.load() || !reference->As<RE::Actor>()) return {};
            return reference;
        }

        Json ReadVariable(RE::Actor* actor, const Variable& variable) {
            const RE::BSFixedString name(variable.name.c_str());
            if (variable.type == "bool") { bool value{}; if (actor->GetGraphVariableImplBool(name, value)) return value; }
            if (variable.type == "int") { std::int32_t value{}; if (actor->GetGraphVariableImplInt(name, value)) return value; }
            if (variable.type == "float") { float value{}; if (actor->GetGraphVariableImplFloat(name, value) && std::isfinite(value)) return value; }
            return nullptr;
        }

        Json AI(RE::Actor* actor) {
            Json data{{"inCombat", actor->IsInCombat()}, {"combatTarget", Summary(actor->currentCombatTarget.get().get())},
                {"linkedReference", Summary(actor->GetLinkedRef(nullptr))}};
            if (const auto* process = actor->currentProcess) {
                const auto& package = process->currentPackage;
                data["processLevel"] = process->processLevel;
                data["package"] = Summary(package.package);
                data["procedureIndex"] = package.currentProcedureIndex;
                data["procedureType"] = package.package ? static_cast<int>(package.package->procedureType.underlying()) : -1;
                data["packageTarget"] = Summary(package.target.get().get());
                data["processTarget"] = Summary(process->target.get().get());
                data["followTarget"] = Summary(process->followTarget.get().get());
                data["location"] = Summary(process->genericLocation.get().get());
                data["secondLocation"] = Summary(process->genericSecondLocation.get().get());
                data["idleTarget"] = Summary(process->idleTarget.get().get());
                data["ignoringCombat"] = process->ignoringCombat;
                if (const auto* high = process->middleHigh) {
                    data["idle"] = Summary(high->currentIdle);
                    data["furniture"] = Summary(high->currentFurniture.get().get());
                }
            }
            return data;
        }

        Json State(RE::Actor* actor) {
            Json data{{"actor", Summary(actor)}, {"loaded3D", actor->Get3D() != nullptr}};
            data["race"] = Summary(actor->race);
            data["animation"] = WeaponGraphProbe::Snapshot(actor);
            data["ai"] = AI(actor);
            data["variables"] = Json::array();
            for (auto& variable : variables) {
                const auto value = ReadVariable(actor, variable);
                if (recording && value != variable.value)
                    ActorLab::Record(actor->GetFormID(), "Variable changed", {{"name", variable.name}, {"before", variable.value}, {"after", value}});
                if (value != variable.value) variable.changedAt = Clock::now();
                variable.value = value;
                if (value.is_number() || value.is_boolean()) {
                    variable.history.push_back(value.is_boolean() ? (value.get<bool>() ? 1.0F : 0.0F) : value.get<float>());
                    if (variable.history.size() > 120) variable.history.pop_front();
                }
                data["variables"].push_back({{"name", variable.name}, {"type", variable.type}, {"value", value},
                    {"original", variable.original}, {"history", variable.history}, {"changed", Clock::now() - variable.changedAt < std::chrono::seconds(2)}});
            }
            // Only the address: a held reference would keep the manager alive after its actor unloads.
            RE::BSTSmartPointer<RE::BSAnimationGraphManager> graphManager;
            actor->GetAnimationGraphManagerImpl(graphManager);
            graphSink = graphManager ? static_cast<RE::BSTEventSink<RE::BSAnimationGraphEvent>*>(graphManager.get()) : nullptr;
            if (const auto* values = RE::ActorValue::GetSingleton(); values && values->health)
                data["health"] = actor->GetActorValue(*values->health);
            const auto position = actor->GetPosition();
            const auto angle = actor->data.angle;
            data["position"] = {position.x, position.y, position.z};
            data["rotation"] = {angle.x, angle.y, angle.z};
            if (initialTransform.is_null()) initialTransform = {{"position", data["position"]}, {"rotation", data["rotation"]},
                {"cell", actor->GetParentCell() ? actor->GetParentCell()->GetFormID() : 0}};
            return data;
        }

        Json Capture(RE::Actor* actor) {
            auto data = DevToolsService::Get().BuildActorInspector(actor->GetFormID());
            data["actorLab"] = State(actor);
            data["factions"] = Json::array();
            if (auto* handler = RE::TESDataHandler::GetSingleton())
                for (auto* faction : handler->GetFormArray<RE::TESFaction>())
                    if (faction && actor->IsInFaction(faction)) data["factions"].push_back(Summary(faction));
            return data;
        }

        void Publish() {
            LoadRecipes();
            auto report = latest;
            report["targetID"] = std::format("{:08X}", pinnedID.load());
            report["recording"] = recording.load();
            report["inventory"] = inventory;
            report["conditions"] = conditions;
            report["omods"] = omods;
            report["subgraphs"] = subgraphs;
            report["snapshotA"] = snapshotA;
            report["snapshotB"] = snapshotB;
            report["differences"] = differences;
            report["recipes"] = recipes;
            report["lastAction"] = lastAction;
            report["recipeRun"] = {{"name", runningName}, {"running", !runningSteps.empty()}, {"nextStep", nextStep}, {"results", recipeResults}};
            {
                std::scoped_lock lock(eventsMutex);
                report["events"] = events;
                report["droppedEvents"] = droppedEvents;
            }
            ui::Model::Get().Set(ui::Channel::ActorLab, std::move(report));
        }

        Json Export() {
            Publish();
            const auto data = ui::Model::Get().Get(ui::Channel::ActorLab);
            const auto directory = Directory();
            if (directory.empty()) return Result(false, "F4SE log directory is unavailable");
            std::error_code error;
            std::filesystem::create_directories(directory, error);
            const auto path = directory / std::format("actor-{:08X}-{}.json", pinnedID.load(),
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - epoch).count());
            std::ofstream file(path);
            if (!file) return Result(false, "Could not create actor report");
            file << data->dump(2, ' ', false, Json::error_handler_t::replace);
            return Result(file.good(), "Exported " + PathText(path));
        }

        class HitSink final : public RE::BSTEventSink<RE::TESHitEvent> {
            RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent& event, RE::BSTEventSource<RE::TESHitEvent>*) override {
                auto victim = event.target, attacker = event.cause;
                if (event.usesHitData) {
                    if (!victim) victim = event.hitData.target.get();
                    if (!attacker) attacker = event.hitData.aggressor.get();
                }
                const auto id = pinnedID.load();
                if (!recording || ((!victim || victim->GetFormID() != id) && (!attacker || attacker->GetFormID() != id)))
                    return RE::BSEventNotifyControl::kContinue;
                Json hit{{"victim", Summary(victim.get())}, {"attacker", Summary(attacker.get())},
                    {"sourceFormID", std::format("{:08X}", event.sourceFormID)},
                    {"projectileFormID", std::format("{:08X}", event.projectileFormID)}, {"usesHitData", event.usesHitData}};
                if (event.usesHitData) {
                    const auto& data = event.hitData;
                    hit.update({{"weapon", Summary(data.weapon.object)}, {"ammo", Summary(data.ammo)},
                        {"healthDamage", data.healthDamage}, {"totalDamage", data.totalDamage}, {"physicalDamage", data.physicalDamage},
                        {"resistedPhysicalDamage", data.resistedPhysicalDamage}, {"resistedTypedDamage", data.resistedTypedDamage},
                        {"percentBlocked", data.percentBlocked}, {"limb", data.damageLimb.underlying()},
                        {"limbDamage", data.targetedLimbDamage}, {"flags", data.flags.underlying()},
                        {"criticalEffect", Summary(data.criticalEffect)}, {"hitEffect", Summary(data.hitEffect)}});
                }
                ActorLab::Record(id, "Hit", std::move(hit));
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        Json Action(RE::Actor* actor, const Json& request) {
            const auto operation = request.value("operation", "");
            if (operation == "record") {
                if (request.value("enabled", false)) {
                    AnimEventProbe::Install();
                    WeaponGraphProbe::Install();
                    static HitSink sink;
                    static bool installed = false;
                    if (!installed) { if (auto* source = RE::TESHitEvent::GetEventSource()) { source->RegisterSink(&sink); installed = true; } }
                }
                recording = request.value("enabled", false);
                return Result(true, recording ? "Actor recording started" : "Actor recording paused");
            }
            if (operation == "watchVariable") {
                const auto name = request.value("name", ""), type = request.value("type", "float");
                if (name.empty() || name.size() > 128 || (type != "bool" && type != "int" && type != "float")) return Result(false, "Enter a variable name and valid type");
                if (variables.size() >= 32) return Result(false, "At most 32 variables can be watched");
                for (const auto& variable : variables) if (variable.name == name) return Result(false, "Variable is already watched");
                Variable variable{name, type};
                variable.value = ReadVariable(actor, variable);
                if (variable.value.is_null()) return Result(false, "Variable was not found with this type on the actor's loaded graph");
                variables.push_back(std::move(variable));
                return Result(true, "Watching " + name);
            }
            if (operation == "setVariable" || operation == "restoreVariable" || operation == "unwatchVariable") {
                const auto found = std::ranges::find(variables, request.value("name", ""), &Variable::name);
                if (found == variables.end()) return Result(false, "Variable is no longer watched");
                if (operation == "unwatchVariable") { variables.erase(found); return Result(true, "Variable removed from watch list"); }
                const auto old = ReadVariable(actor, *found);
                if (old.is_null()) return Result(false, "Variable is unavailable on the current graph");
                auto value = operation == "restoreVariable" ? found->original : request.value("value", Json());
                if (!GraphValueValid(found->type, value)) return Result(false, "Value does not fit the watched variable type");
                bool success = false;
                const RE::BSFixedString name(found->name.c_str());
                if (found->type == "bool" && value.is_boolean()) success = actor->SetGraphVariableBool(name, value.get<bool>());
                if (found->type == "int")
                    success = actor->SetGraphVariableInt(name, value.get<int>());
                if (found->type == "float" && value.is_number() && std::isfinite(value.get<float>())) success = actor->SetGraphVariableFloat(name, value.get<float>());
                if (success && found->original.is_null()) found->original = old;
                return Result(success, success ? "Animation variable updated" : "Invalid value or the graph refused the change");
            }
            if (operation == "event") {
                const auto name = request.value("event", "");
                if (name.empty() || name.size() > 128) return Result(false, "Enter an animation event name");
                const bool accepted = actor->NotifyAnimationGraphImpl(RE::BSFixedString(name.c_str()));
                return Result(accepted, accepted ? "Animation event accepted" : "Animation event refused");
            }
            if (operation == "command" || operation == "reevaluate" || operation == "stopCombat") {
                if (operation == "stopCombat") { actor->StopCombat(); return Result(true, "Stopped combat on pinned actor"); }
                const auto command = TargetedConsoleCommand(actor->GetFormID(), operation == "reevaluate" ? "evp" : request.value("command", ""));
                if (!command) return Result(false, "Enter one reference command without a target prefix");
                RE::Console::ExecuteCommand(command->c_str());
                auto result = Result(true, "Submitted " + *command);
                if (const auto* log = RE::ConsoleLog::GetSingleton(); log && !log->buffer.empty()) {
                    const auto size = log->buffer.size();
                    const auto start = size > 8192 ? size - 8192 : 0;
                    result["consoleTail"] = std::string(log->buffer.data() + start, size - start);
                    result["outputNote"] = "Console tail immediately after submission; may include earlier lines or omit deferred output";
                }
                return result;
            }
            if (operation == "restoreTransform") {
                if (initialTransform.is_null() || !actor->GetParentCell() || actor->GetParentCell()->GetFormID() != initialTransform.value("cell", 0u))
                    return Result(false, "Transform can only be restored in the cell where this actor was pinned");
                constexpr std::array axes{"x", "y", "z"};
                for (std::size_t i = 0; i < 3; ++i) {
                    RE::Console::ExecuteCommand(std::format("{:08X}.setpos {} {}", actor->GetFormID(), axes[i], initialTransform["position"][i].get<float>()).c_str());
                    RE::Console::ExecuteCommand(std::format("{:08X}.setangle {} {}", actor->GetFormID(), axes[i], initialTransform["rotation"][i].get<float>() * 57.2957795F).c_str());
                }
                return Result(true, "Submitted original actor transform");
            }
            if (operation == "inventory") { inventory = DevToolsService::Get().BuildActorInspector(actor->GetFormID()); return Result(true, i18n::Text("Inventory refreshed")); }
            if (operation == "inspectStack" || operation == "modifyMod") {
                omods = Inventory(actor, request, operation == "modifyMod");
                inventory = DevToolsService::Get().BuildActorInspector(actor->GetFormID());
                return Result(omods.value("success", false), omods.value("message", i18n::Text("OMOD inspection updated")));
            }
            if (operation == "conditions") { conditions = Conditions(actor, request); return Result(conditions.value("success", false), conditions.value("message", i18n::Text("Conditions inspected"))); }
            if (operation == "subgraphs") { subgraphs = Subgraphs(actor); return Result(subgraphs.value("success", false), subgraphs.value("message", i18n::Text("Subgraph requirements inspected"))); }
            if (operation == "snapshotA" || operation == "snapshotB") {
                auto snapshot = Capture(actor);
                if (!snapshot.value("success", false)) return Result(false, snapshot.value("message", i18n::Text("Actor snapshot could not be captured")));
                (operation == "snapshotA" ? snapshotA : snapshotB) = std::move(snapshot);
                if (!snapshotA.is_null() && !snapshotB.is_null()) differences = Differences(snapshotA, snapshotB);
                return Result(true, "Captured " + operation.substr(8));
            }
            if (operation == "export") return Export();
            return Result(false, "Unknown Actor Lab action");
        }
    }

    bool ActorLab::IsRecording(std::uint32_t actorID) { return actorID != 0 && recording.load() && actorID == pinnedID.load(); }

    void ActorLab::Record(std::uint32_t actorID, std::string_view kind, Json data) {
        if (!IsRecording(actorID)) return;
        std::scoped_lock lock(eventsMutex);
        if (!IsRecording(actorID)) return;
        events.push_back({{"sequence", ++eventSequence}, {"timeMs", std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - epoch).count()},
            {"actorID", std::format("{:08X}", actorID)}, {"kind", kind}, {"data", std::move(data)}});
        if (events.size() > 2000) { events.pop_front(); ++droppedEvents; }
    }

    void ActorLab::GraphEvent(const void* manager, const RE::BSAnimationGraphEvent& event) {
        if (manager == graphSink.load() && IsRecording(pinnedID.load()))
            Record(pinnedID.load(), "Animation raised", {{"event", event.tag.c_str()}, {"payload", event.payload.c_str()}});
    }

    void ActorLab::Reset(bool keepSnapshots) {
        recording = false;
        pinnedID = 0;
        pinned = {};
        graphSink = nullptr;
        runningSteps.clear();
        runningName.clear();
        nextStep = 0;
        recipeResults.clear();
        variables.clear();
        initialTransform = nullptr;
        previousState = nullptr;
        latest = {{"success", false}, {"message", i18n::Text("Pin a loaded actor to begin. The pin stays fixed when the console selection changes.")}};
        lastAction = nullptr;
        inventory = conditions = omods = subgraphs = Json::object();
        if (!keepSnapshots) { snapshotA = snapshotB = nullptr; differences = Json::array(); }
        { std::scoped_lock lock(eventsMutex); events.clear(); droppedEvents = 0; }
        Publish();
    }

    Json ActorLab::Handle(const Json& request) {
        LoadRecipes();
        const auto operation = request.value("operation", "refresh");
        if (operation == "refresh") { subscribedUntil = Clock::now() + std::chrono::seconds(3); Poll(); Publish(); return Result(true, "Actor Lab refreshed"); }
        if (operation == "pin") {
            auto* form = RE::TESForm::GetFormByID(FormID(request.value("formID", "")));
            auto* actor = form ? form->As<RE::Actor>() : nullptr;
            if (!actor || !actor->Get3D()) return Result(false, "Select a loaded actor with 3D");
            Reset(true);
            pinned = actor->GetHandle();
            pinnedID = actor->GetFormID();
            subscribedUntil = Clock::now() + std::chrono::seconds(3);
            inventory = DevToolsService::Get().BuildActorInspector(actor->GetFormID());
            conditions = omods = Json::object();
            latest = State(actor);
            latest["success"] = true;
            Publish();
            return Result(true, "Actor pinned; changing the console selection will not change this target");
        }
        if (operation == "clearEvents") { { std::scoped_lock lock(eventsMutex); events.clear(); droppedEvents = 0; } Publish(); return Result(true, "Trace cleared"); }
        if (operation == "export") return Export();
        if (operation == "stopRecipe") { runningSteps.clear(); Publish(); return Result(true, "Recipe stopped"); }
        if (operation == "saveRecipe" || operation == "deleteRecipe") {
            const auto name = request.value("name", "");
            if (name.empty() || name.size() > 80) return Result(false, "Recipe name must be 1–80 characters");
            auto saved = recipes;
            if (operation == "saveRecipe") {
                auto steps = request.value("steps", Json());
                if (const auto error = ValidateRecipe(steps); !error.empty()) return Result(false, error);
                saved[name] = std::move(steps);
            } else saved.erase(name);
            const auto directory = Directory();
            if (directory.empty()) return Result(false, "F4SE log directory is unavailable");
            std::error_code error;
            std::filesystem::create_directories(directory, error);
            const auto temporary = directory / "recipes.json.tmp";
            std::ofstream file(temporary);
            file << saved.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
            file.close();
            if (!file.good() || !MoveFileExW(temporary.c_str(), (directory / "recipes.json").c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return Result(false, "Could not save recipes; previous saved recipes were retained");
            recipes = std::move(saved);
            Publish();
            return Result(true, "Recipes saved");
        }
        auto reference = Resolve();
        auto* actor = reference ? reference->As<RE::Actor>() : nullptr;
        if (!actor || !actor->Get3D()) return Result(false, "Pinned actor is no longer loaded");
        if (FormID(request.value("targetID", "")) != actor->GetFormID()) return Result(false, "Pinned target changed; refresh before acting");
        if (operation == "runRecipe") {
            if (!runningSteps.empty()) return Result(false, "Stop the current recipe first");
            const auto name = request.value("name", "");
            if (!recipes.contains(name)) return Result(false, "Recipe was not found");
            runningSteps = recipes.at(name);
            runningName = name;
            nextStep = 0;
            recipeResults.clear();
            nextStepAt = Clock::now() + std::chrono::milliseconds(runningSteps[0].value("delayMs", 0));
            Publish(); return Result(true, "Recipe started on the pinned actor");
        }
        auto result = Action(actor, request);
        lastAction = {{"request", request}, {"result", result}};
        latest = State(actor);
        latest["success"] = true;
        Publish();
        return result;
    }

    void ActorLab::Poll() {
        if (!pinnedID) return;
        if (!recording && runningSteps.empty() && Clock::now() > subscribedUntil) return;
        auto reference = Resolve();
        auto* actor = reference ? reference->As<RE::Actor>() : nullptr;
        if (!actor || !actor->Get3D()) {
            recording = false;
            graphSink = nullptr;
            runningSteps.clear();
            latest.update({{"success", false}, {"loaded3D", false}, {"message", i18n::Text("Pinned actor is unloaded. Copy or export the captured report, reload it, or pin another actor.")}});
            Publish(); return;
        }
        if (!runningSteps.empty() && Clock::now() >= nextStepAt) {
            auto step = runningSteps[nextStep];
            const auto action = step.value("action", "");
            step["operation"] = action == "traceOn" || action == "traceOff" ? "record" : action;
            step["enabled"] = action == "traceOn";
            auto result = Action(actor, step);
            lastAction = {{"request", step}, {"result", result}};
            recipeResults.push_back({{"step", nextStep + 1}, {"request", step}, {"result", result}});
            if (!result.value("success", false) || ++nextStep == runningSteps.size()) runningSteps.clear();
            else nextStepAt = Clock::now() + std::chrono::milliseconds(runningSteps[nextStep].value("delayMs", 0));
        }
        latest = State(actor);
        latest["success"] = true;
        Json changing{{"animation", latest.value("animation", Json())}, {"ai", latest.value("ai", Json())}, {"health", latest.value("health", Json())}};
        if (recording && !previousState.is_null() && changing != previousState)
            Record(actor->GetFormID(), "Actor state changed", {{"changes", Differences(previousState, changing)}});
        previousState = std::move(changing);
        if (Clock::now() <= subscribedUntil) Publish();
    }

    std::optional<Json> ActorLab::Command(std::string_view command) {
        if (!command.starts_with("b21 ")) return std::nullopt;
        command.remove_prefix(4);
        const auto space = command.find(' ');
        const auto verb = command.substr(0, space);
        const std::string argument(space == std::string_view::npos ? "" : command.substr(space + 1));
        Json request{{"targetID", std::format("{:08X}", pinnedID.load())}};
        if (verb == "watchactor") request.update({{"operation", "pin"}, {"formID", argument}});
        else if (verb == "dumpgraphs") { request["operation"] = "refresh"; Handle(request); return Export(); }
        else if (verb == "traceanim") {
            if (argument != "on" && argument != "off") return Result(false, "Use b21 traceanim on or off");
            request.update({{"operation", "record"}, {"enabled", argument == "on"}});
        } else if (verb == "snapshot") {
            if (argument != "a" && argument != "b") return Result(false, "Use b21 snapshot a or b");
            request["operation"] = argument == "a" ? "snapshotA" : "snapshotB";
        }
        else if (verb == "diffactor") { Publish(); return Export(); }
        else if (verb == "restoretransform") request["operation"] = "restoreTransform";
        else if (verb == "runrecipe") request.update({{"operation", "runRecipe"}, {"name", argument}});
        else return Result(false, "Unknown b21 command");
        return Handle(request);
    }
}
